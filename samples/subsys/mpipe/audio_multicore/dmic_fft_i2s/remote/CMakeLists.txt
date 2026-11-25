# Copyright 2026 NXP
# SPDX-License-Identifier: Apache-2.0

# HiFi4 image of dmic_fft_i2s: the gain -> fft -> ifft -> gain pipeline the
# Cortex-M33 runs here, served by the audio eRPC binding of the pipeline
# server. The elements run on the DSP library of the mpipe audio subsystem;
# NATUREDSP_DIR and NATUREDSP_LIB are read by that subsystem.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dmic_fft_i2s_remote)

target_sources(app PRIVATE src/main.c)

# Split the image into the sections the Cortex-M33 loads, as the RTxxx AMP samples do
include(${ZEPHYR_BASE}/samples/boards/nxp/adsp/rtxxx/common/remote-dsp-imgs.cmake)
