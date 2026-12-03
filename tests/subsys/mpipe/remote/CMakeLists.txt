# Copyright 2026 NXP
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(mpipe_remote_test)

file(GLOB app_sources src/*.c)
target_sources(app PRIVATE ${app_sources})

# The function server needs no eRPC: its logic is built here as an
# application without the Multimedia Pipeline builds it, from its sources.
target_sources(app PRIVATE
  ${ZEPHYR_BASE}/subsys/mpipe/erpc/func_server/mpipe_func_server.c
  ${ZEPHYR_BASE}/subsys/mpipe/erpc/func_server/mpipe_func_server_vid.c
)
