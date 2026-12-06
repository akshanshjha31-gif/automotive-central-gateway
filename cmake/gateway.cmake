# Copyright (c) 2026 Akshansh Jha
# SPDX-License-Identifier: Apache-2.0
#
# Shared build logic for the firmware application and the Ztest suites.

get_filename_component(GW_ROOT ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)

# Hardware-independent core (no threads, no drivers).
set(GW_CORE_SOURCES
  ${GW_ROOT}/src/core/gw_frame.c
  ${GW_ROOT}/src/core/gw_route.c
  ${GW_ROOT}/src/core/gw_stats.c
  ${GW_ROOT}/src/core/gw_fault.c
  ${GW_ROOT}/src/core/gw_diag_proto.c
)

# Runtime modules (Zephyr kernel + CAN driver API; no sockets).
set(GW_RUNTIME_SOURCES
  ${GW_ROOT}/src/app/gw_app.c
  ${GW_ROOT}/src/can/gw_can.c
  ${GW_ROOT}/src/routing/gw_router.c
  ${GW_ROOT}/src/diagnostics/gw_diag_handler.c
  ${GW_ROOT}/src/health/gw_health.c
)

set(GW_UDP_SOURCES ${GW_ROOT}/src/diagnostics/gw_diag_udp.c)

# gw_generate_routes(<target> <yaml> <symbol>)
# Validates <yaml> with tools/configuration_validator.py at build time and
# compiles the generated C table, exported as `const struct gw_route_table
# <symbol>`. An invalid YAML file fails the build.
function(gw_generate_routes target yaml symbol)
  set(out ${CMAKE_CURRENT_BINARY_DIR}/generated/${symbol}.c)
  add_custom_command(
    OUTPUT ${out}
    COMMAND ${PYTHON_EXECUTABLE} ${GW_ROOT}/tools/configuration_validator.py
            generate ${yaml} --symbol ${symbol}
            --max-routes ${CONFIG_GW_MAX_ROUTES} -o ${out}
    DEPENDS ${yaml} ${GW_ROOT}/tools/configuration_validator.py
    COMMENT "Validating and generating routing table from ${yaml}"
    VERBATIM
  )
  target_sources(${target} PRIVATE ${out})
endfunction()
