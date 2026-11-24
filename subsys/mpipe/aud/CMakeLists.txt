#
# Copyright 2025 NXP
#
# SPDX-License-Identifier: Apache-2.0
#

if(CONFIG_MPIPE_AUD)
  zephyr_library_sources(
    mpipe_aud_buffer_pool.c
    mpipe_aud_dmic_src.c
    mpipe_aud_gain.c
    mpipe_aud_i2s_codec_sink.c
    mpipe_aud_raw_parser.c
    mpipe_aud_src.c
    mpipe_aud.c
  )

  zephyr_library_sources_ifdef(CONFIG_MPIPE_AUD_FFT mpipe_aud_transform.c mpipe_aud_fft.c)

  if(CONFIG_MPIPE_AUD_DSP_LIBRARY_NATUREDSP)
    zephyr_get(NATUREDSP_DIR)
    zephyr_get(NATUREDSP_LIB)

    if(NOT NATUREDSP_LIB)
      set(NATUREDSP_LIB ${NATUREDSP_DIR}/libnaturedsp.a)
    endif()

    if(NOT EXISTS ${NATUREDSP_DIR}/include/NatureDSP_Signal_fft.h)
      message(FATAL_ERROR
        "CONFIG_MPIPE_AUD_DSP_LIBRARY_NATUREDSP: set NATUREDSP_DIR to the NatureDSP "
        "directory (include/NatureDSP_Signal_fft.h not found in '${NATUREDSP_DIR}')"
      )
    endif()

    if(NOT EXISTS ${NATUREDSP_LIB})
      message(FATAL_ERROR "NatureDSP library ${NATUREDSP_LIB} not found: set NATUREDSP_LIB")
    endif()

    zephyr_library_sources(naturedsp/mpipe_aud_naturedsp_gain.c)
    zephyr_library_sources_ifdef(CONFIG_MPIPE_AUD_FFT naturedsp/mpipe_aud_naturedsp_fft.c)
    zephyr_library_include_directories(${NATUREDSP_DIR}/include)
    zephyr_link_libraries(${NATUREDSP_LIB})
    # GNU ld relaxation moves the aligned zero-overhead loops of the library
    zephyr_ld_options(-Wl,--no-relax)
  endif()

  zephyr_library_sources_ifdef(CONFIG_MPIPE_AUD_PIPELINE_SERVER mpipe_aud_pipeline_server.c)

  zephyr_library_sources_ifdef(CONFIG_MPIPE_RPC
    mpipe_aud_buffer_pool_client.c
    mpipe_aud_transform_client.c
  )
endif()
