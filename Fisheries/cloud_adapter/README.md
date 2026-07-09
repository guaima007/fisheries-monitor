# Fisheries Cloud Adapter

This folder holds both cloud-side bridges for the fisheries project:

1. `aqua_agent_adapter.py` — sensor-alarm diagnosis (Qwen-Flash via
   DashScope direct, optional QwenPaw fallback)
2. `voice_gateway.py` — ESP32-S3-Zero voice node bridge (WebSocket PCM
   upstream, DashScope ASR + Qwen-Omni streaming TTS, MQTT to main board)

Data flow:

```text
ESP32 main board -> EMQX Cloud MQTT -> Python adapters -> DashScope / Qwen-Omni
Qwen / Qwen-Omni -> Python adapters -> EMQX Cloud MQTT -> ESP32 main board
ESP32-S3-Zero voice node <-> voice_gateway.py (WebSocket bidirectional PCM)
```

Camera preview flow:

```text
OV2640 -> custom ESP32-S3 PCB -> WebSocket JPEG -> vision_stream_server.py
       -> browser /stream.mjpg and /processed.mjpg
       -> optional vision_llm_adapter.py snapshot analysis
```

The ESP32 main board remains the final controller. Both adapters and the
LLMs can only request actions. ESP32 local rules still reject unsafe
commands, such as water pump ON when the water level is low.

## 1. Get a DashScope API key

Both adapters call Alibaba Cloud DashScope. Get a key at
<https://dashscope.console.aliyun.com/> and put it in `.env` as
`DASHSCOPE_API_KEY`.

This replaces the previous QwenPaw Desktop dependency. If you still want
to run QwenPaw for debugging, set `LLM_BACKEND=qwenpaw` in `.env` and
follow the legacy QwenPaw setup; otherwise the default `LLM_BACKEND=dashscope`
needs no local LLM server.

## 2. Create an EMQX Cloud deployment

Use Serverless or Dedicated Flex. For the first version, use TLS MQTT:

```text
mqtts://<your-emqx-host>:8883
```

Create MQTT username/password in EMQX Cloud access control.

## 3. Configure ESP32 in VSCode

Open ESP-IDF menuconfig in VSCode and set:

```text
Agent Bridge
  Wi-Fi SSID
  Wi-Fi password

Fisheries MQTT Bridge
  MQTT broker URI       mqtts://<your-emqx-host>:8883
  MQTT username         <your-mqtt-username>
  MQTT password         <your-mqtt-password>
  MQTT device id        fishery-001
  MQTT topic prefix     fisheries/fishery-001
  MQTT state period ms  1000
```

The project defaults enable 16 MB flash, PSRAM, and the mbedTLS certificate
bundle for TLS MQTT.

## 4. Install and run the adapter

```powershell
cd cloud_adapter
py -3.11 -m venv .venv
.\.venv\Scripts\Activate.ps1
pip install -r requirements.txt
Copy-Item .env.example .env
notepad .env
chcp 65001
$env:PYTHONUTF8="1"
$env:PYTHONIOENCODING="utf-8"
python .\aqua_agent_adapter.py
```

Fill `.env`:

```text
MQTT_HOST=<your-emqx-host>
MQTT_PORT=8883
MQTT_USERNAME=<your-mqtt-username>
MQTT_PASSWORD=<your-mqtt-password>
MQTT_TLS=true
MQTT_PREFIX=fisheries/fishery-001
QWENPAW_API=http://127.0.0.1:8088/api/console/chat
QWENPAW_AGENT_ID=default
QWENPAW_USER_ID=fishery-agent
QWENPAW_SESSION_ID=fishery-001
QWENPAW_CHANNEL=console
MIN_COMMAND_INTERVAL_SEC=30
HEALTH_CHECK_INTERVAL_SEC=60
AGENT_TRIGGER_COOLDOWN_SEC=30
```

If QwenPaw Desktop prints another local port, update `QWENPAW_API`. For example,
if it prints `http://127.0.0.1:4163`, use:

```text
QWENPAW_API=http://127.0.0.1:4163/api/console/chat
```

No ESP32 firmware change is needed.

## 4.1 OV2640 vision preview gateway

Start the PC-side WebSocket and browser preview gateway before flashing or
resetting the custom PCB in full stream mode:

```powershell
cd E:\software_prj\esp_prj\Fisheries\cloud_adapter
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_vision_preview.ps1
```

Defaults:

```text
ESP32 video WebSocket: ws://<PC_IP>:8766/video
Browser preview:       http://127.0.0.1:8081/
Raw stream:            http://127.0.0.1:8081/stream.mjpg
Processed stream:      http://127.0.0.1:8081/processed.mjpg
Snapshot:              http://127.0.0.1:8081/snapshot.jpg
Stats:                 http://127.0.0.1:8081/stats.json
```

If the ESP32 config still points to `ws://192.168.10.101:8766/video`, make
sure the PC running this script uses that LAN address, or update
`CONFIG_VIDEO_STREAM_URI` in the custom PCB project.

Optional dataset capture:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_vision_preview.ps1 `
  -SaveDir .\vision_dataset -SaveEvery 10 -Label normal
```

Three-fish YOLO detection:

```powershell
# 1. Collect labeled images into E:\software_prj\esp_prj\dataset\fish3.
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_vision_preview.ps1 `
  -SaveDir E:\software_prj\esp_prj\dataset\fish3\images\train `
  -SaveEvery 10 -Label fish_black -SaveFlat

# 2. Train on PC and copy the result to .\models\fish3_best.pt.
yolo detect train model=yolo11n.pt data=E:\software_prj\esp_prj\dataset\fish3\data.yaml imgsz=416 epochs=80 batch=8

# 3. Run the edge gateway with detection and MQTT publishing.
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_vision_preview.ps1 -AiBackend yolo
```

When `MQTT_HOST` is set in `.env`, the gateway publishes structured fish
detection JSON to:

```text
fisheries/fishery-001/vision/state
fisheries/fishery-001/vision/event
```

Use `-MqttDisable` for preview-only tests. The expected YOLO classes are
`fish_black`, `fish_red_white`, and `fish_yellow`; class IDs `0/1/2` are also
accepted by the gateway.

`AGENT_TRIGGER_COOLDOWN_SEC` prevents repeated AI calls while the same alarm is
continuously reported. The default is 30 seconds.

## 4.2 Windows terminal Chinese output

If Chinese text is garbled in PowerShell or the VSCode terminal, run these
commands before starting the adapter:

```powershell
chcp 65001
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new()
$OutputEncoding = [System.Text.UTF8Encoding]::new()
$env:PYTHONUTF8="1"
$env:PYTHONIOENCODING="utf-8"
python .\aqua_agent_adapter.py
```

To make this permanent for PowerShell:

```powershell
notepad $PROFILE
```

Add:

```powershell
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new()
$OutputEncoding = [System.Text.UTF8Encoding]::new()
$env:PYTHONUTF8="1"
$env:PYTHONIOENCODING="utf-8"
```

The adapter prints Chinese in the PC terminal, but publishes English summaries
to `fisheries/fishery-001/agent/history` so the LVGL UI can stay English-only.

## 4.3 PC voice/text command input

The first competition version uses the PC as the listener and ESP32 as the
speaker. The adapter supports two input modes:

```text
VOICE_INPUT_MODE=console
```

This is the recommended stable demo mode. Type the recognized Chinese command
in the adapter terminal:

```text
打开气泵
关闭气泵
打开水泵
关闭水泵
自动模式
手动模式
当前水质怎么样
为什么水泵不能启动
当前有没有告警
```

Control commands are published to `fisheries/fishery-001/cmd`. ESP32 still makes
the final safety decision and returns `cmd_ack`. Query commands are sent to
QwenPaw and the result is written to `agent/history`.

To use the PC microphone directly:

```text
VOICE_INPUT_MODE=speech
VOICE_LANGUAGE=zh-CN
VOICE_PHRASE_TIME_LIMIT_SEC=5
```

Install optional microphone dependencies:

```powershell
pip install SpeechRecognition
pip install PyAudio
```

If `PyAudio` installation fails on Windows, keep `VOICE_INPUT_MODE=console` for
the first demo. The board-side ESP32 voice output still works through the MP3
prompts on the TF card.

On-device speech recognition was considered and rejected in favor of
a separate ESP32-S3-Zero voice node + this `voice_gateway`. See
`PHASE2_BOARD_VOICE.md` for the architecture decision and section 4.3
below for the running setup.

## 4.3 ESP32-S3-Zero voice node + voice_gateway

The dedicated voice path uses an ESP32-S3-Zero with an INMP441 microphone
streaming 16 kHz / 16-bit / mono PCM over WebSocket to
`voice_gateway.py`. The gateway runs DashScope Paraformer real-time ASR
(or a console mock when no API key is configured) and bridges recognized
commands into the existing MQTT `cmd` / `agent/history` topics. The main
board firmware is unchanged.

Architecture and node firmware: `../../voice_node_esp32_s3_zero/README.md`.

### Run the gateway

The gateway shares `.env` with the adapter. Relevant variables (already in
`.env.example`):

```text
VOICE_GATEWAY_HOST=0.0.0.0
VOICE_GATEWAY_PORT=8765
VOICE_GATEWAY_WS_PATH=/audio
VOICE_GATEWAY_ASR_MODE=console       # console | dashscope
DASHSCOPE_API_KEY=
DASHSCOPE_ASR_MODEL=paraformer-realtime-v2
```

Two modes:

- `console` (default, no API key needed): the gateway opens the WebSocket
  for the voice node, but recognized commands come from the PC keyboard
  `> ` prompt. Use this to validate the WebSocket link, MQTT bridge, and
  main-board relay/voice playback without a working mic or DashScope key.
- `dashscope`: real ASR. Set `DASHSCOPE_API_KEY` to an Alibaba Cloud
  DashScope key and switch `VOICE_GATEWAY_ASR_MODE=dashscope`. Audio from
  the voice node is sent to Paraformer real-time v2; recognized text is
  sent directly to the same local command rules as the adapter
  (打开气泵 / 关闭气泵 / 打开水泵 / 关闭水泵 / 自动模式 / 手动模式 /
  当前水质 / 为什么水泵不能启动 / 当前有没有告警). Diagnostic queries
  reuse the adapter's QwenPaw integration.

Start the gateway in a separate terminal from the adapter:

```powershell
cd cloud_adapter
.\.venv\Scripts\Activate.ps1
chcp 65001
$env:PYTHONUTF8="1"
$env:PYTHONIOENCODING="utf-8"
python .\voice_gateway.py
```

Expected boot output (console mode):

```text
[gateway] MQTT prefix: fisheries/fishery-001
[gateway] WebSocket: ws://0.0.0.0:8765/audio
[gateway] ASR mode: console
[voice] console input enabled. Type Chinese commands such as: 打开气泵 / 当前水质怎么样
```

When the ESP32-S3-Zero connects you will see `[ws] voice node connected
from <ip>` and a per-second `[ws] pcm bytes=...` line. At the `> ` prompt
type `打开气泵` and the main board should click the air relay and play
`air_on_ok.mp3`. This validates the full MQTT chain without the mic.

### Coexistence with `aqua_agent_adapter.py`

Both `aqua_agent_adapter.py` and `voice_gateway.py` publish to the same
`fisheries/fishery-001/cmd` and `agent/history` topics. They can run at
the same time — both feed the same main board. The adapter still handles
QwenPaw diagnostic queries triggered by sensor alarms; the gateway only
handles voice. To avoid duplicate commands within 30 s, keep the adapter's
`MIN_COMMAND_INTERVAL_SEC=30` default.

## 4.4 Feishu notification + phone remote call

This demo path adds mobile notification cards and a phone browser call page:

```text
MQTT event / vision event / rejected cmd_ack
  -> notify_gateway.py
  -> Feishu robot card
  -> phone opens /call/fishery-001
  -> voice_gateway.py /phone WebSocket
  -> ESP32 voice node /audio WebSocket
```

`voice_gateway.py` now serves three routes on the same port:

```text
ws://<PC_IP>:8765/audio
ws://<PC_IP>:8765/phone
http://<PC_IP>:8765/call/fishery-001
```

Phone microphone capture normally requires HTTPS on mobile browsers. For a
reliable public demo, expose the gateway through Cloudflare Tunnel, ngrok, or
frp with HTTPS, then set:

```text
CALL_PUBLIC_BASE_URL=https://your-public-demo-domain
```

For quick dry-run notification testing, leave `FEISHU_WEBHOOK_URL` empty. The
gateway will print the notification content and call URL without sending.

Feishu robot variables:

```text
FEISHU_WEBHOOK_URL=https://open.feishu.cn/open-apis/bot/v2/hook/...
FEISHU_WEBHOOK_SECRET=
NOTIFY_COOLDOWN_SEC=20
NOTIFY_REPEAT_SEC=120
CALL_PUBLIC_BASE_URL=
STATUS_PUBLIC_URL=
VISION_PREVIEW_URL=http://127.0.0.1:8081/
```

Run the voice gateway:

```powershell
cd E:\software_prj\esp_prj\Fisheries\cloud_adapter
.\.venv\Scripts\Activate.ps1
chcp 65001
$env:PYTHONUTF8="1"
$env:PYTHONIOENCODING="utf-8"
python .\voice_gateway.py
```

Run the notification gateway in another terminal:

```powershell
cd E:\software_prj\esp_prj\Fisheries\cloud_adapter
.\.venv\Scripts\Activate.ps1
chcp 65001
$env:PYTHONUTF8="1"
$env:PYTHONIOENCODING="utf-8"
python .\notify_gateway.py
```

The notification gateway subscribes to:

```text
fisheries/fishery-001/event
fisheries/fishery-001/vision/event
fisheries/fishery-001/cmd_ack
fisheries/fishery-001/agent/history
fisheries/fishery-001/call/state
```

It sends cards for non-normal vision events, warning/alarm device events,
rejected control commands, and selected agent alarm summaries.

## 5. MQTT topics

ESP32 publishes:

```text
fisheries/fishery-001/state
fisheries/fishery-001/event
fisheries/fishery-001/cmd_ack
```

ESP32 subscribes:

```text
fisheries/fishery-001/cmd
fisheries/fishery-001/agent/history
```

Adapter publishes:

```text
fisheries/fishery-001/cmd
fisheries/fishery-001/agent/history
```

## 6. MQTTX quick test

Connect MQTTX to EMQX Cloud with TLS enabled, then subscribe:

```text
fisheries/fishery-001/#
```

Manual air pump command:

```json
{
  "request_id": "mqttx-air-on",
  "target": "air",
  "on": true,
  "reason": "manual mqttx test"
}
```

Publish it to:

```text
fisheries/fishery-001/cmd
```

Expected ACK:

```json
{
  "request_id": "mqttx-air-on",
  "ok": true,
  "reason": "ok",
  "air_on": true,
  "water_on": false
}
```

Low-water water pump tests should be rejected by ESP32.

## 7. QwenPaw skill guidance

Add the rules from `qwenpaw_fisheries_skill.md` to a QwenPaw custom skill or to
the workspace system guidance used for this project.

The adapter already injects the most important safety rules into every prompt,
but keeping the same rules in QwenPaw makes the behavior more stable.

The adapter also prepends `/no_think` and asks the model to return final JSON
immediately. This reduces Qwen thinking-mode latency when the selected model
honors `/no_think`. If your provider exposes a dedicated thinking switch, also
disable it in the QwenPaw model settings. If the selected model is always a
reasoning model, use a non-reasoning or flash model for faster responses.

The expected QwenPaw JSON format separates PC-terminal Chinese from LVGL English:

```json
{
  "summary_zh": "溶氧过低，建议开启气泵。",
  "summary_ui": "Low oxygen detected. Air pump start requested.",
  "action": {
    "target": "air",
    "on": true,
    "reason_zh": "溶氧低于安全阈值",
    "reason": "Low oxygen below safe threshold"
  }
}
```
