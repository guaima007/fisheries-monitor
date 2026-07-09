# OpenAIglasses 风格语音路线

## 目标

当前先把摄像头路线放到后面，副板转为语音优先：

```text
INMP441
    ↓ I2S PCM
ESP32-S3 副板
    ↓ WebSocket PCM
PC voice_gateway.py
    ↓ ASR / Qwen-Omni / MQTT
主控 ESP32-S3
    ↓
屏幕显示、日志记录、本地安全裁决
```

这个路线和 `OpenAIglasses_for_Navigation` 的思路一致：端侧设备负责采集和传输，PC 边缘网关负责语音识别、大模型和反馈。

## 当前固件配置

副板当前切换为语音优先：

```text
# CONFIG_VISION_NODE_ENABLE is not set
CONFIG_VISION_NODE_ENABLE_VOICE=y
```

也就是：

- 不启动摄像头任务，避免 `NO-SOI` 干扰 WiFi 和日志。
- 启动 INMP441 采音。
- 启动 WebSocket 音频上传。
- 启动 NS4168/喇叭下行播放通道。

## INMP441 接线

当前 custom PCB 固件固定使用：

| INMP441 引脚 | ESP32-S3 GPIO |
|---|---:|
| SCK / BCLK | GPIO12 |
| WS / LRCL | GPIO13 |
| SD / DOUT | GPIO14 |
| VCC | 3.3V |
| GND | GND |
| L/R | GND 或按模块标注选择左声道 |

当前软件默认：

```text
CONFIG_VOICE_NODE_MIC_SLOT_LEFT=y
CONFIG_VOICE_NODE_SAMPLE_RATE=16000
CONFIG_VOICE_NODE_PCM_CHUNK_MS=20
CONFIG_VOICE_NODE_MIC_SHIFT=8
CONFIG_VOICE_NODE_MIC_GAIN_Q8=4096
```

如果接好后 `raw_avg/pcm_avg` 接近 0，优先检查 `L/R` 声道选择。INMP441 的 `L/R` 脚会决定数据出现在左声道还是右声道；如果硬件接成右声道，需要改成：

```text
# CONFIG_VOICE_NODE_MIC_SLOT_LEFT is not set
CONFIG_VOICE_NODE_MIC_SLOT_RIGHT=y
```

## PC 网关启动

进入：

```powershell
cd E:\software_prj\esp_prj\Fisheries\cloud_adapter
```

安装依赖：

```powershell
pip install -r requirements.txt
```

启动语音网关：

```powershell
python .\voice_gateway.py
```

`.env` 里关键项：

```text
VOICE_GATEWAY_HOST=0.0.0.0
VOICE_GATEWAY_PORT=8765
VOICE_GATEWAY_WS_PATH=/audio
VOICE_GATEWAY_ASR_MODE=dashscope
DASHSCOPE_API_KEY=你的 key
DASHSCOPE_ASR_MODEL=paraformer-realtime-v2
VOICE_GATEWAY_QUERY_MODE=local 或 omni
```

副板固件里的 WebSocket URI 要指向 PC：

```text
CONFIG_VOICE_NODE_GATEWAY_URI="ws://<PC_IP>:8765/audio"
```

## 正常日志

副板正常应看到：

```text
INMP441 ready: rate=16000 bclk=12 ws=13 din=14 shift=8 gain_q8=4096 slot=left
ws client initialized, uri=ws://<PC_IP>:8765/audio
connected to gateway
hello sent
hello_ack ok, stream ready
mic raw_avg=... raw_peak=... pcm_avg=... pcm_peak=... sent=... ws=1 ready=1
```

PC 端正常应看到：

```text
[gateway] ASR mode: dashscope
[asr] DashScope ASR connected
[ws] voice node connected
```

如果说话后识别成功，应看到 ASR 文本和 MQTT 发布日志。

## 调参顺序

### 1. 先确认有声音

看副板日志：

```text
mic raw_avg=...
mic raw_peak=...
pcm_avg=...
pcm_peak=...
```

判断：

- 安静环境 `pcm_avg` 很低，正常。
- 对着麦克风说话时 `pcm_avg` 明显上升，正常。
- 一直接近 0，多半是接线、声道或供电问题。
- `pcm_peak` 经常接近 32767，说明增益过大。

### 2. 声音太小

优先确认 INMP441 距离和开孔，再调：

```text
CONFIG_VOICE_NODE_MIC_GAIN_Q8=4096
```

可试：

```text
8192  # 32x
```

如果削顶，降回：

```text
2048  # 8x
1024  # 4x
```

### 3. 无有效人声

如果 PC 端能收到 PCM，但 ASR 没结果：

- 检查 `VOICE_GATEWAY_ASR_MODE=dashscope`。
- 检查 `DASHSCOPE_API_KEY`。
- 直接用普通话短句测试，例如“打开增氧机”“现在水质怎么样”。

### 4. 回声问题

当前副板有播放抑制：

```text
CONFIG_VOICE_NODE_ECHO_SUPPRESS_MS=300
```

如果喇叭播放时麦克风把 TTS 又上传，增加到：

```text
600
800
```

## 比赛展示说法

建议表述：

> 副板作为语音边缘采集节点，INMP441 采集 16 kHz PCM，通过 WebSocket 低延迟上传到 PC 边缘网关；网关完成 DashScope ASR 和 Qwen 多模态/语言模型诊断，再通过 MQTT 回传主控板。主控板只接收诊断建议和控制请求，最终动作仍由本地安全规则裁决。

这个路线比把语音、大模型和摄像头 AI 全塞进 ESP32-S3 更稳定，也更接近参考项目的实际架构。
