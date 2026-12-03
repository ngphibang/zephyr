# Copyright 2026 NXP
#
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(jpeg_dec_multicore_remote)

# The server of the video transform client of the Multimedia Pipeline: the
# function server and what carries its calls over eRPC, on one endpoint.
include(${ZEPHYR_BASE}/subsys/mpipe/erpc/mpipe_erpc.cmake)
if(CONFIG_JPEG_DEC_REMOTE_ERPC_C_SETUP)
  mpipe_erpc_function_server(app VID C_SETUP)
else()
  mpipe_erpc_function_server(app VID SERVERS 1)
endif()

target_sources(app PRIVATE src/main.c)
