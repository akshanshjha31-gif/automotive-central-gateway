# Copyright (c) 2026 Akshansh Jha
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(automotive_central_gateway LANGUAGES C)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/gateway.cmake)

# Routing policy source; override with -DGW_ROUTES_YAML=<file>
set(GW_ROUTES_YAML ${CMAKE_CURRENT_SOURCE_DIR}/config/routes.yaml CACHE FILEPATH
    "Routing configuration compiled into the firmware")

target_include_directories(app PRIVATE ${GW_ROOT}/include)
target_sources(app PRIVATE src/main.c ${GW_CORE_SOURCES} ${GW_RUNTIME_SOURCES})
target_sources_ifdef(CONFIG_GW_DIAG_UDP app PRIVATE ${GW_UDP_SOURCES})
gw_generate_routes(app ${GW_ROUTES_YAML} gw_routes_default)
