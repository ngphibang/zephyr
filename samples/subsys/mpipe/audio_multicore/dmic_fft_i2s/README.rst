.. zephyr:code-sample:: mpipe-dmic-fft-i2s
   :name: Microphone to codec through an FFT on HiFi4 with mpipe
   :relevant-api: mpipe_aud mpipe_base

   Play the microphone signal on the audio codec after a gain, an FFT, an inverse FFT and a
   second gain, all computed on the HiFi4 DSP.

Overview
********

This sample runs an mpipe pipeline on the Cortex-M33 core 0 of the MIMXRT700-EVK, with a
sub-pipeline on the HiFi4 DSP:

.. code-block:: none

   Cortex-M33:  dmic_src -> caps_filter -> queue -> hifi4 -> i2s_sink
                                                      |
   HiFi4:                 app_src -> gain -> fft -> ifft -> gain -> app_sink

- ``dmic_src`` captures 32-bit PCM from the left and right on-board digital microphones
  (MICFIL), the two channels interleaved, by default at 16 kHz in blocks of 16 ms (256 samples
  per channel).
- ``caps_filter`` fixes the PCM format to the one the HiFi4 pipeline takes.
- ``queue`` moves the rest of the pipeline to a second thread so that capture never waits for
  the HiFi4 or the codec. It holds two blocks and drops the oldest one when they fall behind.
- ``hifi4`` is an mpipe audio transform client: it hands each block to the HiFi4 pipeline and
  gets the result back.
- ``i2s_sink`` plays the blocks on the WM8962 codec over SAI0.

On the HiFi4, in the pipeline of ``remote/src/main.c``:

- the first ``gain`` scales the samples of both channels, by 8 by default.
- ``fft`` turns each channel of a block into its complex spectrum: a 256-point float FFT, with no
  window and no overlap, giving the 129 bins from DC to Nyquist (``MPIPE_MEDIA_AUDIO_FFT``). The
  spectrum of the right channel follows that of the left one.
- ``ifft`` turns each spectrum back into PCM: the left channel to the left side of a 32-bit
  stereo block, the right channel to the right side.
- the second ``gain`` scales the samples again, by the same factor by default.

Nothing changes the spectrum between ``fft`` and ``ifft``, so the codec plays the microphone
signal amplified twice, by 64 in all by default, and delayed by the pipeline. The two stages are
where a frequency-domain process, such as a filter or a noise suppressor, would go.

All the audio computation runs on the HiFi4 DSP; the Cortex-M33 only captures, plays and moves
the data.

HiFi4 server
============

The Cortex-M33 boots the HiFi4 image with ``dsp_start()``, then talks to the eRPC server of the
HiFi4 over RPMsg-Lite on MU4, on the endpoint ``mpipe_aud``. Both sides are generated with
``erpcgen`` from :zephyr_file:`subsys/mpipe/erpc/mpipe_stream.erpc`, the calls every client element
makes, and :zephyr_file:`subsys/mpipe/erpc/aud/mpipe_aud_format.erpc` and
:zephyr_file:`subsys/mpipe/erpc/aud/mpipe_aud_property.erpc`, the audio ones. The
``hifi4`` element has the one eRPC channel (``mpipe_erpc_aud_channel_get()``). The HiFi4 boot
code and the image embedding come from the RTxxx AMP samples
(:zephyr_file:`samples/boards/nxp/adsp/rtxxx/common`). The selection of the HiFi4 board, used to
build the Zephyr HiFi4 image, is in
:zephyr_file:`samples/subsys/mpipe/audio_multicore/dmic_fft_i2s/remote-dsp-board-select.cmake`.

The HiFi4 image is the ``remote`` directory of this sample, built by sysbuild as image
``remote``. Its ``main()`` builds the pipeline in C, puts it behind an ``mpipe_pipeline_server``
and serves it with ``mpipe_erpc_aud_server_run()``: the endpoint has this one pipeline, its
function 0. When the pipeline first goes to PAUSED, ``hifi4`` opens function 0 with
``mpipe_stream_open``. The formats are set at
the two ends of the HiFi4 pipeline only: the elements inside negotiate the spectrum between
``fft`` and ``ifft`` among themselves.

The client owns the buffers. After opening the pipeline, it asks the server what the buffers
need, one at a time aligned to the 256-byte HiFi4 cache line, and allocates its input and output
buffers when the pipeline starts, sized for the negotiated formats. Each pool lays them out as a
memory slab in its own slice of ``mpipe_aud_shm``, 128 KB of shared SRAM at ``0x20588000`` that
both cores reach at the same address, next to the RPMsg-Lite memory at ``0x20584000``
(``CONFIG_MPIPE_AUD_BUFFER_POOL_CLIENT_ZEPHYR_REGION``). The Cortex-M33 maps it uncached. For
each block ``hifi4``:

#. copies its input into one of its input buffers, unless it is already one,
#. sends the input and output buffer addresses in an eRPC request,
#. the HiFi4 invalidates the input from its cache, pushes it through the four elements on one
   thread, and flushes the output.

One block costs one eRPC round trip; the spectra never leave the HiFi4. Only addresses, formats
and properties travel in the eRPC messages.

The HiFi4 logs on the LPUART of the board, the console of the Cortex-M33 too.

Playback
========

The I2S driver frees each block it has sent back to the memory slab of its stream, so it cannot
take the output buffers of the last stage directly. ``i2s_sink`` copies each block into its own
slab of six blocks with ``i2s_buf_write()``, then releases the stage buffer at once. SAI0 is the
clock controller and drives MCLK to the codec. MICFIL and SAI0 are clocked from the same audio
PLL, so capture and playback run at the same rate.

Configuration
*************

The audio format and the gain are sysbuild options. The Cortex-M33 builds them in as
``DMIC_FFT_I2S_<name>`` (``dmic_fft_i2s.cmake``) and sets them on the HiFi4 pipeline at run
time: the format through the caps negotiation, the gains as properties. The HiFi4 image has no
option of its own for them:

- ``SB_CONFIG_DMIC_FFT_I2S_SAMPLE_RATE``: capture and playback rate in Hz (default 16000, the
  only rate the MICFIL driver captures at).
- ``SB_CONFIG_DMIC_FFT_I2S_FRAME_INTERVAL_US``: duration of one block in microseconds (default
  16000). The samples per block are the FFT length and must be a power of two.
- ``SB_CONFIG_DMIC_FFT_I2S_GAIN_PERCENT``: gain of both gains of the HiFi4 pipeline, in percent
  (default 800). The signal is scaled by this factor twice. The Cortex-M33 sets the first gain
  with the property ``MPIPE_PROP_AUD_REMOTE_GAIN_PERCENT`` and the second with
  ``MPIPE_PROP_AUD_REMOTE_OUT_GAIN_PERCENT`` at startup.

The defaults are in ``sysbuild.conf``; a value given on the command line, such as
``-DSB_CONFIG_DMIC_FFT_I2S_GAIN_PERCENT=400``, takes precedence. The sample must be built with
``--sysbuild``.

The codec output volume is set by ``CONFIG_MPIPE_AUD_I2S_CODEC_SINK_OUTPUT_VOLUME``, about
-15 dB by default.

DSP library
===========

The gain, FFT and inverse FFT elements compute on the DSP library of the mpipe audio subsystem,
``CONFIG_MPIPE_AUD_DSP_LIBRARY``. The ``remote/prj.conf`` of this sample selects
``CONFIG_MPIPE_AUD_DSP_LIBRARY_NATUREDSP``: the Cadence NatureDSP library for HiFi4.
``NATUREDSP_DIR`` is a directory with ``include/`` and ``libnaturedsp.a``; ``NATUREDSP_LIB`` names
another archive. Both are read from the environment or the CMake cache. The library is not part
of Zephyr: it comes with the MCUXpresso SDK, under ``middleware/cadence/naturedsp``. CMake stops
with an error when a file is missing. The image is linked with ``--no-relax``: the library is
built with the Cadence tools, and GNU ld relaxation would move its zero-overhead loops off their
alignment, which faults on the HiFi4.

.. code-block:: console

   west build -b mimxrt700_evk/mimxrt798s/cm33_cpu0 --sysbuild \
      samples/subsys/mpipe/audio_multicore/dmic_fft_i2s -- \
      -DNATUREDSP_DIR=<SDK>/middleware/cadence/naturedsp/hifi4 \
      -DNATUREDSP_LIB=<SDK>/middleware/cadence/naturedsp/hifi4_rt700/libnaturedsp.a

Requirements
************

- MIMXRT700-EVK, with headphones on the audio jack. On a speaker close to the microphones, the
  loop may howl: lower the gain or the codec volume. A loud sound clips: each gain clamps to the
  32-bit range.
- ``erpcgen`` in ``PATH``.

Building and Running
********************

.. zephyr-app-commands::
   :zephyr-app: samples/subsys/mpipe/audio_multicore/dmic_fft_i2s
   :board: mimxrt700_evk/mimxrt798s/cm33_cpu0
   :west-args: --sysbuild
   :goals: build flash
   :compact:

Sample Output
=============

.. code-block:: console

   <inf> dmic_fft_i2s_remote: [DSP] dmic_fft_i2s remote on mimxrt700_evk/mimxrt798s/hifi4
   <inf> dmic_fft_i2s_remote: [DSP] Pipeline: app_src -> gain -> fft -> ifft -> gain -> app_sink
   <inf> main: HiFi4 ready
   <inf> main: Gain (800 %), FFT, IFFT and gain computed on HiFi4
   <inf> main: Loopback started
   <inf> mpipe_aud_dmic_src: Capture started now
   <inf> mpipe_player: Player #0 state: PLAYING

Speak into the microphones: the voice comes out of the headphones.

Changing the gain while it plays
================================

The shell command ``gain`` reads and sets the two gains of the HiFi4 pipeline while it runs. A
new value applies from the next block:

- ``gain``: print the first gain (``in``) and the second one (``out``).
- ``gain <percent> [in|out|both]``: set it, on both gains by default. The HiFi4 takes 0 to
  10000; it refuses other values and keeps the gain it had.

.. code-block:: console

   uart:~$ gain 400 in
   in: 400 %
   uart:~$ gain
   in: 400 %
   out: 800 %
   uart:~$ gain 20000
   <err> mpipe_aud_transform_client: Remote refused property 0x100 = 20000 (-22)
   in: HiFi4 refused 20000 % (-22)

Each gain is one eRPC call, serialized with the processing calls. The gain set at startup is
``SB_CONFIG_DMIC_FFT_I2S_GAIN_PERCENT``; the shell does not change it for the next boot.
