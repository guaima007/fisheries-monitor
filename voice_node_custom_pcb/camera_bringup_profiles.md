# OV2640 Camera Bring-Up Profiles

This project uses the same practical split as OpenAIglasses-style projects:

```text
OV2640 -> ESP32-S3 camera node -> WebSocket JPEG stream -> PC edge gateway -> browser / vision LLM
```

The ESP32-S3 should first prove stable camera capture before Wi-Fi streaming and AI are enabled.

## Current Hardware Pins

```text
OV2640 D0-D7 : GPIO42/45/46/41/16/18/17/40
OV2640 XCLK  : GPIO21
OV2640 PCLK  : GPIO15
OV2640 VSYNC : GPIO38
OV2640 HREF  : GPIO39
OV2640 PWDN  : GPIO47
SCCB SDA/SCL : GPIO2/GPIO1
```

## Profile 1: Minimal Boot

Purpose: check whether the board is quiet with no periodic peripheral load.

Switch command:

```powershell
cd E:\software_prj\esp_prj\voice_node_custom_pcb
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\set_camera_profile.ps1 -Profile minimal
```

```text
CONFIG_VOICE_NODE_MINIMAL_BOOT_DIAG=y
# CONFIG_VISION_NODE_CAMERA_ONLY_DIAG is not set
```

Expected log:

```text
minimal boot diagnostic mode
minimal diagnostic idle
```

If the board still makes periodic noise in this profile, inspect the power path first.

## Profile 2: Camera Only

Purpose: isolate OV2640 capture from Wi-Fi, MQTT, video WebSocket, microphone, and speaker.

Switch command:

```powershell
cd E:\software_prj\esp_prj\voice_node_custom_pcb
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\set_camera_profile.ps1 -Profile camera
```

```text
# CONFIG_VOICE_NODE_MINIMAL_BOOT_DIAG is not set
CONFIG_VISION_NODE_CAMERA_ONLY_DIAG=y
```

Expected log:

```text
camera-only diagnostic mode
camera sensor=OV2640
OV2640 timing applied: pclk_div=31 pclk_edge=1
camera ready
fps capture=
```

Current conservative timing:

```text
CONFIG_VISION_NODE_CAMERA_XCLK_HZ=6000000
CONFIG_VISION_NODE_CAMERA_PCLK_DIV=31
CONFIG_VISION_NODE_CAMERA_PCLK_INVERT=y
# CONFIG_VIDEO_STREAM_SENSOR_JPEG is not set
```

If this profile makes periodic power noise or prints repeated capture failures, focus on:

```text
3V3 ripple / drop
OV2640 local decoupling
XCLK/PCLK signal integrity
HREF/VSYNC continuity
D0-D7 order and soldering
camera module ground return
```

## Profile 3: Full Video Stream

Purpose: restore the OpenAIglasses-style preview path after camera-only is stable.

Switch command:

```powershell
cd E:\software_prj\esp_prj\voice_node_custom_pcb
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\set_camera_profile.ps1 -Profile stream
```

```text
# CONFIG_VOICE_NODE_MINIMAL_BOOT_DIAG is not set
# CONFIG_VISION_NODE_CAMERA_ONLY_DIAG is not set
CONFIG_VISION_NODE_ENABLE=y
CONFIG_VIDEO_STREAM_ENABLE=y
```

Start the PC gateway first:

```powershell
cd E:\software_prj\esp_prj\Fisheries\cloud_adapter
python vision_stream_server.py
```

Then flash the ESP32-S3 and open the browser preview served by the PC gateway.

## JPEG FPS Profiles

Use these after JPEG mode is confirmed stable. The ESP32-S3 CPU at 240 MHz helps
WebSocket send, memory copies, and task scheduling, but JPEG preview FPS is mostly
limited by camera clock, frame size, JPEG byte size, Wi-Fi throughput, and the
capture period.

Default voice-first operation:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\set_camera_profile.ps1 -Profile jpeg-voice
```

```text
CONFIG_VISION_NODE_ENABLE=y
# CONFIG_VISION_NODE_START_ON_BOOT is not set
```

The board boots with Wi-Fi, microphone upload, and the voice WebSocket active.
The camera and video stream start only after the PC voice gateway recognizes a
monitor phrase such as `打开监控` or `打开摄像头` and sends `monitor_control /
vision_start` to the node.

Stable fallback:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\set_camera_profile.ps1 -Profile jpeg-stable
```

```text
CPU=240MHz
format=JPEG
capture_period=100ms
xclk=6MHz
pclk_div=31
target=up to about 10fps
```

Fast default:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\set_camera_profile.ps1 -Profile jpeg-fast
```

```text
CPU=240MHz
format=JPEG
capture_period=50ms
xclk=10MHz
pclk_div=16
target=up to about 20fps
```

Voice + camera balance:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\set_camera_profile.ps1 -Profile jpeg-voice
```

```text
CPU=240MHz
format=JPEG
capture_period=80ms
xclk=10MHz
pclk_div=16
jpeg_quality=16
send_timeout=120ms
target=stable voice plus camera streaming
```

Turbo experiment:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\set_camera_profile.ps1 -Profile jpeg-turbo
```

```text
CPU=240MHz
format=JPEG
capture_period=33ms
xclk=16MHz
pclk_div=8
target=up to about 30fps if wiring, power, and Wi-Fi are clean
```

In JPEG mode the firmware uses two frame buffers and `CAMERA_GRAB_LATEST`. The
video WebSocket path also uses a latest-frame async sender, so network stalls
drop stale video frames instead of blocking camera capture or voice handling.
Watch:

```text
camera ready: cpu_mhz=240 frame=QVGA format=JPEG ... fb_count=2
fps capture=...
fps stream=...
async sent=... dropped=... failed=...
invalid jpeg frame
video send failed
Brownout
```

If voice and video are enabled together, start with `jpeg-voice`. If `dropped`
climbs quickly but voice stays normal, Wi-Fi throughput is the bottleneck and
the drop policy is doing its job. If `jpeg-fast` or `jpeg-turbo` causes flower
screen, `invalid jpeg frame`, or resets, step back to `jpeg-stable` first. If
image quality is more important than FPS, keep QVGA and raise
`CONFIG_VISION_NODE_CAMERA_JPEG_QUALITY` numerically to reduce byte size, or
lower it numerically for better quality and larger frames.

## Decision Table

```text
Minimal quiet + camera-only quiet + FPS OK:
  Restore Wi-Fi/video stream and test PC preview.

Minimal quiet + camera-only noisy:
  Camera power/timing is the trigger. Do not tune WebSocket yet.

Camera-only FPS OK but preview flower screen later:
  Re-check RGB565 byte order, PCLK edge, and D0-D7 mapping.

Camera-only repeated capture failed:
  Re-check PWDN, SCCB, XCLK, PCLK, HREF, VSYNC, and 3V3 transient drop.

Brownout or rst loop:
  Fix power before camera timing.
```

## Restore After Diagnostics

Before returning to normal streaming firmware, disable both diagnostic modes:

```text
# CONFIG_VOICE_NODE_MINIMAL_BOOT_DIAG is not set
# CONFIG_VISION_NODE_CAMERA_ONLY_DIAG is not set
```
