/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * UDP transport for the diagnostic protocol and the CAN-to-Ethernet stream.
 *
 * Two threads:
 *  - gw_diag:   blocking recvfrom() on the server socket, one request ->
 *               at most one response; processing is bounded (no blocking
 *               calls inside gw_diag_handle()).
 *  - gw_stream: takes frames from the stream queue and sends them to the
 *               current subscriber from a separate socket, so the two
 *               threads never share a socket.
 * Socket failures are retried with exponential backoff (1 s .. 30 s);
 * CAN routing is unaffected while Ethernet is unavailable.
 */

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/socket.h>

#include <gw/gw_diag.h>
#include <gw/gw_diag_proto.h>
#include <gw/gw_fault.h>
#include <gw/gw_stats.h>

LOG_MODULE_REGISTER(gw_diag_udp, CONFIG_GW_LOG_LEVEL);

#define BACKOFF_MIN_MS 1000U
#define BACKOFF_MAX_MS 30000U

K_THREAD_STACK_DEFINE(gw_diag_stack, CONFIG_GW_DIAG_STACK_SIZE);
K_THREAD_STACK_DEFINE(gw_stream_stack, CONFIG_GW_STREAM_STACK_SIZE);
static struct k_thread diag_thread;
static struct k_thread stream_thread;
static atomic_t server_ready;

/* +1 so that an oversized datagram is detected (n > MAX) rather than
 * silently truncated to a valid-looking length.
 */
static uint8_t rx_buf[GW_DIAG_MAX_PACKET + 1];
static uint8_t tx_buf[GW_DIAG_MAX_PACKET];
static uint8_t stream_buf[GW_DIAG_HDR_LEN + 4 + GW_DIAG_FRAME_FIXED_LEN + GW_CAN_MAX_LEN];

bool gw_diag_udp_ready(void)
{
	return atomic_get(&server_ready) != 0;
}

static void peer_from_sockaddr(const struct net_sockaddr_in *sa, struct gw_diag_peer *p)
{
	memset(p, 0, sizeof(*p));
	if (sa->sin_family == NET_AF_INET) {
		p->family = 4;
		memcpy(p->addr, &sa->sin_addr, 4);
		p->port = net_ntohs(sa->sin_port);
	}
}

static void sockaddr_from_peer(const struct gw_diag_peer *p, struct net_sockaddr_in *sa)
{
	memset(sa, 0, sizeof(*sa));
	sa->sin_family = NET_AF_INET;
	memcpy(&sa->sin_addr, p->addr, 4);
	sa->sin_port = net_htons(p->port);
}

static int open_server_socket(void)
{
	struct net_sockaddr_in addr = {
		.sin_family = NET_AF_INET,
		.sin_port = net_htons(CONFIG_GW_DIAG_UDP_PORT),
	};
	int s = zsock_socket(NET_AF_INET, NET_SOCK_DGRAM, NET_IPPROTO_UDP);

	if (s < 0) {
		return -errno;
	}
	if (zsock_bind(s, (struct net_sockaddr *)&addr, sizeof(addr)) < 0) {
		int err = -errno;

		(void)zsock_close(s);
		return err;
	}
	return s;
}

static void diag_thread_fn(void *p1, void *p2, void *p3)
{
	uint32_t backoff = BACKOFF_MIN_MS;

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	for (;;) {
		int s = open_server_socket();

		if (s < 0) {
			(void)gw_fault_set_active(GW_FAULT_ETH_INIT, (uint32_t)(-s));
			LOG_ERR("diag socket setup failed (%d), retry in %u ms", s, backoff);
			k_msleep(backoff);
			backoff = MIN(backoff * 2U, BACKOFF_MAX_MS);
			continue;
		}
		(void)gw_fault_clear_active(GW_FAULT_ETH_INIT);
		backoff = BACKOFF_MIN_MS;
		atomic_set(&server_ready, 1);
		LOG_INF("diagnostic server listening on UDP port %d", CONFIG_GW_DIAG_UDP_PORT);

		for (;;) {
			struct net_sockaddr_in from;
			net_socklen_t fromlen = sizeof(from);
			struct gw_diag_peer peer;
			ssize_t n = zsock_recvfrom(s, rx_buf, sizeof(rx_buf), 0,
						   (struct net_sockaddr *)&from, &fromlen);
			size_t out;

			if (n < 0) {
				if (errno == EINTR || errno == EAGAIN) {
					continue;
				}
				LOG_ERR("recvfrom failed (%d), reopening socket", -errno);
				(void)gw_fault_set_active(GW_FAULT_ETH_INIT, (uint32_t)errno);
				break;
			}
			peer_from_sockaddr(&from, &peer);
			out = gw_diag_handle(rx_buf, (size_t)n, &peer, tx_buf, sizeof(tx_buf));
			if (out > 0U) {
				(void)zsock_sendto(s, tx_buf, out, 0, (struct net_sockaddr *)&from,
						   fromlen);
			}
		}
		atomic_clear(&server_ready);
		(void)zsock_close(s);
		k_msleep(BACKOFF_MIN_MS);
	}
}

static void stream_thread_fn(void *p1, void *p2, void *p3)
{
	int s = -1;
	uint16_t seq = 0;
	struct gw_frame f;

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	for (;;) {
		struct gw_diag_peer peer;
		struct net_sockaddr_in to;
		size_t len;

		(void)gw_diag_stream_dequeue(&f, K_FOREVER);

		if (s < 0) {
			s = zsock_socket(NET_AF_INET, NET_SOCK_DGRAM, NET_IPPROTO_UDP);
			if (s < 0) {
				gw_stats_inc(GW_STAT_ETH_STREAM_DROP);
				k_msleep(BACKOFF_MIN_MS); /* bounded retry; queue keeps
							     filling/dropping */
				continue;
			}
		}
		if (!gw_diag_stream_peer(&peer)) {
			continue; /* unsubscribed meanwhile: frame discarded */
		}
		len = gw_diag_encode_stream(stream_buf, sizeof(stream_buf), seq++,
					    k_uptime_get_32(), &f);
		sockaddr_from_peer(&peer, &to);
		if (len > 0U && zsock_sendto(s, stream_buf, len, 0, (struct net_sockaddr *)&to,
					     sizeof(to)) == (ssize_t)len) {
			gw_stats_inc(GW_STAT_ETH_STREAM_TX);
		} else {
			gw_stats_inc(GW_STAT_ETH_STREAM_DROP);
		}
	}
}

int gw_diag_udp_start(void)
{
	k_thread_create(&diag_thread, gw_diag_stack, K_THREAD_STACK_SIZEOF(gw_diag_stack),
			diag_thread_fn, NULL, NULL, NULL, CONFIG_GW_DIAG_THREAD_PRIO, 0, K_NO_WAIT);
	k_thread_name_set(&diag_thread, "gw_diag");
	k_thread_create(&stream_thread, gw_stream_stack, K_THREAD_STACK_SIZEOF(gw_stream_stack),
			stream_thread_fn, NULL, NULL, NULL, CONFIG_GW_STREAM_THREAD_PRIO, 0,
			K_NO_WAIT);
	k_thread_name_set(&stream_thread, "gw_stream");
	return 0;
}
