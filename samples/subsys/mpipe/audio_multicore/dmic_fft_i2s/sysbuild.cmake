# Copyright 2026 NXP
# SPDX-License-Identifier: Apache-2.0

# The HiFi4 image is ./remote, which runs the gain -> fft -> ifft -> gain
# sub-pipeline; the Cortex-M33 image embeds it.

# Sysbuild passes its cache to every image: the Cortex-M33 reads these in
# dmic_fft_i2s.cmake
foreach(opt SAMPLE_RATE FRAME_INTERVAL_US GAIN_PERCENT)
  set(DMIC_FFT_I2S_${opt} ${SB_CONFIG_DMIC_FFT_I2S_${opt}} CACHE INTERNAL "")
endforeach()

# The HiFi4 board of each supported target comes from remote-dsp-board-select.cmake.
# dsp-load.cmake looks for the image under the name "remote".
include(${APP_DIR}/remote-dsp-board-select.cmake)

ExternalZephyrProject_Add(
  APPLICATION remote
  SOURCE_DIR ${APP_DIR}/remote
  BOARD ${REMOTE_BOARD}
  BUILD_ONLY TRUE
)

add_dependencies(${DEFAULT_IMAGE} remote)
sysbuild_add_dependencies(CONFIGURE ${DEFAULT_IMAGE} remote)
