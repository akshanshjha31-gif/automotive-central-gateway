# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(gw_eth_link LANGUAGES C)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/gateway.cmake)
target_include_directories(app PRIVATE ${GW_ROOT}/include)
target_sources(app PRIVATE src/test_eth_link.c ${GW_CORE_SOURCES} ${GW_RUNTIME_SOURCES}
               ${GW_UDP_SOURCES})
gw_generate_routes(app ${GW_ROOT}/config/routes.yaml gw_routes_default)
