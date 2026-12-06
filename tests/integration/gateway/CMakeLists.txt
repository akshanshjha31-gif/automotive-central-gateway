# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(gw_integration LANGUAGES C)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/gateway.cmake)
target_include_directories(app PRIVATE ${GW_ROOT}/include src)
target_sources(app PRIVATE
  src/harness.c
  src/test_can_routing.c
  src/test_faults.c
  src/test_diag_handler.c
  ${GW_CORE_SOURCES}
  ${GW_RUNTIME_SOURCES}
)
# Integration tests run against the production routing policy
gw_generate_routes(app ${GW_ROOT}/config/routes.yaml gw_routes_default)
