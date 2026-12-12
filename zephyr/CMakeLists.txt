# Copyright (c) 2026 Akshansh Jha
# SPDX-License-Identifier: Apache-2.0
#
# PlatformIO entry point. PlatformIO only builds the Zephyr app found in
# ./zephyr, so this wrapper points Zephyr back at the real application files
# one level up (prj.conf, Kconfig, boards/*.conf|overlay, src/, config/).
# west keeps using ../CMakeLists.txt; keep the source lists in step with it.
#
# Difference from ../CMakeLists.txt: PlatformIO compiles the app sources
# itself and never runs CMake custom commands, so the routing table is
# generated at configure time (execute_process) instead of build time.
# tools/pio_prebuild.py forces a reconfigure when the routes YAML changes.

cmake_minimum_required(VERSION 3.20.0)

get_filename_component(GW_APP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/.. ABSOLUTE)
set(APPLICATION_CONFIG_DIR ${GW_APP_DIR})
set(KCONFIG_ROOT ${GW_APP_DIR}/Kconfig)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(automotive_central_gateway LANGUAGES C)

include(${GW_APP_DIR}/cmake/gateway.cmake)

set(GW_ROUTES_YAML ${GW_APP_DIR}/config/routes.yaml CACHE FILEPATH
    "Routing configuration compiled into the firmware")

target_include_directories(app PRIVATE ${GW_ROOT}/include)
target_sources(app PRIVATE ${GW_APP_DIR}/src/main.c ${GW_CORE_SOURCES} ${GW_RUNTIME_SOURCES})
target_sources_ifdef(CONFIG_GW_DIAG_UDP app PRIVATE ${GW_UDP_SOURCES})

# Configure-time equivalent of gw_generate_routes(app ... gw_routes_default).
set(GW_ROUTES_OUT ${CMAKE_CURRENT_BINARY_DIR}/generated/gw_routes_default.c)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/generated)
execute_process(
  COMMAND ${PYTHON_EXECUTABLE} ${GW_ROOT}/tools/configuration_validator.py
          generate ${GW_ROUTES_YAML} --symbol gw_routes_default
          --max-routes ${CONFIG_GW_MAX_ROUTES} -o ${GW_ROUTES_OUT}
  RESULT_VARIABLE GW_ROUTES_RESULT
)
if(NOT GW_ROUTES_RESULT EQUAL 0)
  message(FATAL_ERROR "Routing configuration ${GW_ROUTES_YAML} is invalid")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             ${GW_ROUTES_YAML} ${GW_ROOT}/tools/configuration_validator.py)
target_sources(app PRIVATE ${GW_ROUTES_OUT})
