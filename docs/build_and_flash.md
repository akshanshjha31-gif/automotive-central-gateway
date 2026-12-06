# Build, flash and test

## Tested versions

| Component | Version | Pinned in |
|---|---|---|
| Zephyr RTOS | **v4.4.2** | `west.yml` |
| Zephyr modules | `cmsis`, `cmsis_6`, `hal_stm32` at the revisions in Zephyr v4.4.2's manifest | `west.yml` (`name-allowlist`) |
| Zephyr SDK | **1.0.1** (minimal bundle + `arm-zephyr-eabi` GNU toolchain) | `.github/workflows/ci.yml` |
| Host OS | Ubuntu 24.04 x86-64 | – |
| CMake / Ninja | 3.28.3 / 1.11.1 | – |
| Host GCC (native_sim) | 13.3.0 | – |
| Python | 3.13 (3.10+ expected to work) | – |
| west | 1.5.0 | – |
| PyYAML / pytest | 6.0.3 / 9.1.1 | `tools/requirements.txt` |

Everything in this repository was built and tested with exactly these
versions. Other versions are untested.

## 1. Workspace setup

This repository is a west **manifest repository**, so `west init -l`
creates a workspace around it:

```bash
mkdir gw-ws && cd gw-ws
git clone <this-repo-url> automotive-central-gateway
pip install west
west init -l automotive-central-gateway
west update --narrow -o=--depth=1
pip install -r zephyr/scripts/requirements-base.txt \
            -r zephyr/scripts/requirements-build-test.txt \
            -r zephyr/scripts/requirements-run-test.txt \
            -r automotive-central-gateway/tools/requirements.txt
```

## 2. Zephyr SDK

```bash
cd ~
SDK=1.0.1
BASE=https://github.com/zephyrproject-rtos/sdk-ng/releases/download/v$SDK
wget $BASE/zephyr-sdk-${SDK}_linux-x86_64_minimal.tar.xz \
     $BASE/toolchain_gnu_linux-x86_64_arm-zephyr-eabi.tar.xz $BASE/sha256.sum
sha256sum -c sha256.sum --ignore-missing
tar xf zephyr-sdk-${SDK}_linux-x86_64_minimal.tar.xz
mkdir -p zephyr-sdk-$SDK/gnu
tar xf toolchain_gnu_linux-x86_64_arm-zephyr-eabi.tar.xz -C zephyr-sdk-$SDK/gnu
zephyr-sdk-$SDK/setup.sh -c        # registers the SDK CMake package
```

`native_sim` builds use the host GCC. The 64-bit variant
`native_sim/native/64` is used throughout, so no 32-bit multilib packages
are needed.

## 3. Build

Run from the workspace root (`gw-ws/`):

| Target | Command |
|---|---|
| Nucleo-F767ZI firmware | `west build -p -b nucleo_f767zi automotive-central-gateway -d build/f767` |
| native_sim firmware | `west build -p -b native_sim/native/64 automotive-central-gateway -d build/sim` |
| Another routing policy | add `-- -DGW_ROUTES_YAML=$PWD/my_routes.yaml` |
| Stack analysis (target) | add `-- -DEXTRA_CONF_FILE=stack-analysis.conf` |

Configuration files that are used:

* `prj.conf`: common settings (CAN, IPv4/UDP sockets, logging)
* `boards/nucleo_f767zi.overlay` / `.conf`: CAN1 + CAN2 pins, bitrate, static IP
* `boards/native_sim*.overlay` / `.conf`: emulated CAN, host sockets (NSOS), test-only inject
* `config/routes.yaml`: routing policy (validated at build time)

An invalid routing configuration fails the build:

```
error: config/routes.yaml: route[1] 'b_to_p' and route[0] 'p_to_b' forward
overlapping identifiers in opposite directions (forwarding loop risk)
```

## 4. Flash and debug (Nucleo-F767ZI)

```bash
west flash -d build/f767                       # default runner: STM32CubeProgrammer
west flash -d build/f767 --runner openocd      # alternative
west debug -d build/f767 --runner openocd      # GDB session
```

The console is the ST-LINK virtual COM port (USART3), 115200 8N1. For
example:

```bash
picocom -b 115200 /dev/ttyACM0
```

> **Not verified on hardware.** The firmware compiles and links for
> `nucleo_f767zi`, but it has not been flashed or run on a board yet. See
> [hardware_setup.md](hardware_setup.md) and [limitations.md](limitations.md).

## 5. Run on native_sim

```bash
./build/sim/zephyr/zephyr.exe              # binds UDP 0.0.0.0:47000 on the host
python3 automotive-central-gateway/tools/diagnostic_client.py status
```

## 6. Tests

From the repository directory:

```bash
cd automotive-central-gateway
python3 tools/test_automation.py               # all levels, summary at the end
python3 tools/test_automation.py ztest e2e     # selected levels
```

| Level | What it runs | Equivalent command |
|---|---|---|
| `config` | YAML validation, invalid examples must fail | `python3 tools/configuration_validator.py validate config/*.yaml` |
| `tools` | pytest for host tools | `python3 -m pytest tools/tests` |
| `ztest` | Ztest unit + integration suites via Twister | `west twister -T tests -p native_sim/native/64` |
| `e2e` | builds native_sim with `tests/e2e/e2e.conf`, runs pytest over UDP | `python3 -m pytest tests/e2e --gateway-exe=build/e2e/zephyr/zephyr.exe` |
| `build` | compiles for `nucleo_f767zi` | see above |

JUnit XML files and logs are written to `build/test-results/`.

The end-to-end tests bind UDP port 47000 on the host, so stop any other
gateway instance before running them.
