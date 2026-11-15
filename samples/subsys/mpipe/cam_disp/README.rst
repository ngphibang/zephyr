.. zephyr:code-sample:: camera-display-sample
   :name: camera-display pipeline
   :relevant-api: mpipe_dt

   Show the frames of a camera on a display, with a pipeline described in the devicetree.

Overview
********

The pipeline of this sample is described in the devicetree: a ``zephyr,mpipe-pipeline`` node holds
one child node per element, and the ``sources`` property of an element names the element it receives
its buffers from. The pipeline is built at boot from that description, and the options of the
framework and of its elements are enabled by the nodes.

The pipeline of ``pipeline.dtsi`` is ``vid_src -> caps_filter -> disp_sink``. A
board overlay completes it with the frame format and the stages its hardware
offers, the PXP rotating the frames on the :zephyr:board:`mimxrt1170_evk` for
example. ``jpeg.overlay`` adds a JPEG decoder and a pixel format converter, for
a source that gives JPEG frames on a board that has a decoder.

The application has no code: the pipeline node has the ``autostart`` property.

Building and Running
********************

native_sim
==========

.. zephyr-app-commands::
   :zephyr-app: samples/subsys/mpipe/cam_disp
   :board: native_sim/native/64
   :snippets: video-sw-generator
   :goals: build
   :compact:

MIMXRT1170-EVK
==============

.. zephyr-app-commands::
   :zephyr-app: samples/subsys/mpipe/cam_disp
   :board: mimxrt1170_evk@B/mimxrt1176/cm7
   :shield: nxp_btb44_ov5640 rk055hdmipi4ma0
   :goals: build flash
   :compact:

MIMXRT700-EVK
=============

.. zephyr-app-commands::
   :zephyr-app: samples/subsys/mpipe/cam_disp
   :board: mimxrt700_evk/mimxrt798s/cm33_cpu0
   :shield: dvp_20pin_ov7670 rk055hdmipi4ma0
   :goals: build flash
   :compact:

The same board decodes JPEG frames with its hardware decoder. Without a camera
that gives them, the video software pattern generator does:

.. zephyr-app-commands::
   :zephyr-app: samples/subsys/mpipe/cam_disp
   :board: mimxrt700_evk/mimxrt798s/cm33_cpu0
   :shield: rk055hdmipi4ma0
   :snippets: video-sw-generator
   :gen-args: -DEXTRA_DTC_OVERLAY_FILE=jpeg.overlay
   :goals: build flash
   :compact:

The player shell drives the pipeline while it runs: ``p`` toggles play and
pause, ``s`` stops, ``r`` replays and ``q`` quits.
