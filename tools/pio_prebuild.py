# Copyright (c) 2026 Akshansh Jha
# SPDX-License-Identifier: Apache-2.0
#
# PlatformIO pre-build hook.
#
# 1. Hide this repo's west.yml from PlatformIO.
#    PlatformIO's Zephyr build script treats a west.yml next to platformio.ini
#    as its own module list. Ours is a west *manifest repository* file (it
#    imports zephyr v4.4.2 with a name-allowlist), a format PlatformIO's
#    installer cannot read ("Failed to install bundled projects! 'path'").
#    framework-zephyr 3.40402.0 already ships the Zephyr v4.4.2 manifest, so
#    make PlatformIO fall back to it. west itself is not affected.
#
# 2. Force a CMake reconfigure when gateway configuration changes.
#    PlatformIO only re-runs CMake when zephyr/CMakeLists.txt or
#    zephyr/prj.conf change. The routing table is generated at CMake
#    configure time (see zephyr/CMakeLists.txt), and prj.conf, Kconfig and
#    the board files live one level up, so touch zephyr/CMakeLists.txt when
#    any of them is newer than the CMake cache.

import os

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

project_dir = env.subst("$PROJECT_DIR")  # noqa: F821
build_dir = env.subst("$BUILD_DIR")  # noqa: F821
board = env.subst("$BOARD")  # noqa: F821

# --- 1. hide west.yml -------------------------------------------------------
_west_manifest = os.path.normcase(os.path.abspath(os.path.join(project_dir, "west.yml")))
_isfile = os.path.isfile


def _isfile_hiding_west_manifest(path):
    try:
        if os.path.normcase(os.path.abspath(path)) == _west_manifest:
            return False
    except (TypeError, ValueError):
        pass
    return _isfile(path)


os.path.isfile = _isfile_hiding_west_manifest

# --- 3. compile the generated routing table -----------------------------------
# PlatformIO compiles the app from src/ only and ignores sources that CMake
# adds to the `app` target. zephyr/CMakeLists.txt writes the routing table to
# $BUILD_DIR/generated/ while the Zephyr framework script runs CMake, so add
# that folder right after the framework step, before the program is linked.
_build_frameworks = env.BuildFrameworks  # noqa: F821


def _build_frameworks_and_routes(environ, frameworks):
    _build_frameworks(frameworks)
    environ.BuildSources("$BUILD_DIR/gw_generated", "$BUILD_DIR/generated")


env.AddMethod(_build_frameworks_and_routes, "BuildFrameworks")  # noqa: F821

# --- 2. reconfigure on configuration changes --------------------------------
inputs = [
    os.path.join(project_dir, "config", "routes.yaml"),
    os.path.join(project_dir, "tools", "configuration_validator.py"),
    os.path.join(project_dir, "prj.conf"),
    os.path.join(project_dir, "Kconfig"),
    os.path.join(project_dir, "Kconfig.gateway"),
    os.path.join(project_dir, "boards", board + ".conf"),
    os.path.join(project_dir, "boards", board + ".overlay"),
]

cache = os.path.join(build_dir, "CMakeCache.txt")
if _isfile(cache):
    cache_mtime = os.path.getmtime(cache)
    if any(_isfile(p) and os.path.getmtime(p) > cache_mtime for p in inputs):
        print("Gateway configuration changed: forcing CMake reconfigure")
        os.utime(os.path.join(project_dir, "zephyr", "CMakeLists.txt"), None)
