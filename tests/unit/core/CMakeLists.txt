# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(gw_unit_core LANGUAGES C)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/gateway.cmake)
target_include_directories(app PRIVATE ${GW_ROOT}/include)
target_sources(app PRIVATE
  src/test_frame.c
  src/test_route.c
  src/test_diag_proto.c
  src/test_stats_fault.c
  ${GW_CORE_SOURCES}
)

# The production routing table must also pass the C validator
gw_generate_routes(app ${GW_ROOT}/config/routes.yaml gw_routes_default)
