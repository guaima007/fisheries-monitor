# 高清视频 + 边缘 AI 视觉方案总结

## 目标效果

希望做出类似 `AI-FanGe/OpenAIglasses_for_Navigation` 的效果：

- 摄像头实时画面清晰、帧率稳定。
- 浏览器可以实时查看视频流。
- 视频画面上可以叠加 AI 检测结果、状态文字、框选区域。
- 语音和大模型可以结合画面结果给出诊断或提示。

这个目标可以做，但核心不是让 ESP32-S3 独立完成复杂视觉 AI，而是采用“摄像头节点 + PC 边缘网关 + 大模型/AI 服务”的架构。

## 参考项目的真实架构

`OpenAIglasses_for_Navigation` 并不是让 ESP32 同时完成高清推流和复杂 AI 推理。

它的实际分工更接近：

```text
ESP32/摄像头客户端
    负责采集视频、WebSocket 上传
        ↓
PC/服务器边缘网关
    负责 YOLO、OpenCV、MediaPipe、大模型、语音处理
        ↓
Web 浏览器
    查看处理后的视频流
        ↓
语音/大模型
    输出导航、识别、反馈结果
```

项目对 PC/服务器端有较高要求，例如 CPU、NVIDIA GPU、CUDA、YOLO 模型等。也就是说，它的“边缘 AI”主要指 PC/服务器边缘端，而不是 MCU 端。

## 我们项目应采用的架构

为了实现类似效果，当前项目应按下面方式拆分：

```text
OV2640/OV5640 摄像头
        ↓
ESP32-S3 副板
    只负责稳定 JPEG 采集和 WebSocket 推流
        ↓
PC vision_stream_server.py
    接收视频流、保存数据集、显示原始流和处理后流
        ↓
PC 边缘 AI / 大模型
    OpenCV/YOLO/Qwen-VL 诊断水箱状态
        ↓
MQTT / EMQX
    发布视觉诊断结果
        ↓
主控 ESP32-S3
    屏幕显示诊断结果，本地安全规则最终裁决继电器动作
```

比赛表述建议：

> ESP32-S3 完成端侧高清视觉采集、低延迟传输和本地安全控制；PC 边缘网关完成视觉 AI 与多模态诊断；主控板执行本地安全裁决，AI 不直接控制继电器。

这样说法更稳，也更符合实际系统能力。

## 当前已经实现的方向

已经将 `vision_stream_server.py` 升级为双流结构：

- `/stream.mjpg`：原始摄像头 JPEG 视频流。
- `/processed.mjpg`：PC 端处理后的视觉流，可叠加 ROI、状态、规则检测结果或 YOLO 检测框。
- `/snapshot.jpg`：给视觉大模型使用的当前截图。
- `/stats.json`：查看帧率、处理状态等信息。

PC 端还新增了视觉大模型适配器：

- 从 `/snapshot.jpg` 获取高清帧。
- 调用 DashScope/Qwen-VL 等视觉模型。
- 通过 MQTT 发布到 `fisheries/fishery-001/vision/llm_result`。
- 主控板只显示结果，不直接执行控制动作。

## 当前摄像头问题总结

### 1. OV2640 的问题

OV2640 曾经可以出 RGB565 画面，但画质模糊、帧率低。切到 JPEG 后容易出现：

```text
NO-SOI - JPEG start marker missing
Failed to get frame: timeout
```

含义：

- 摄像头可能已经在输出数据。
- 但 ESP32-S3 采到的 JPEG 数据头不是 `FF D8`。
- 说明 JPEG 数据流在 DVP 并口采样过程中损坏。

高概率原因：

- PCLK 太快。
- XCLK 太高。
- D0-D7 数据线顺序错误。
- PCLK/HREF/VSYNC 接错或接触不良。
- 杜邦线太长，信号完整性差。
- 供电不稳。
- PSRAM DMA 和双帧缓冲压力过高。

当前已按低速稳定思路改回 OV2640：

```text
XCLK GPIO = GPIO21
XCLK = 10 MHz
PCLK_DIV = 16
Frame = QVGA
Format = JPEG
fb_count = 1
grab_mode = WHEN_EMPTY
JPEG quality = 15
```

目标是先让 QVGA JPEG 连续稳定无 `NO-SOI`，再逐步提高速度和分辨率。

### 2. OV5640 的问题

OV5640 已经成功识别：

```text
Camera PID=0x5640
Detected OV5640 camera
camera sensor=OV5640
support_jpeg=1
```

这说明：

- SCCB 通信正常。
- 摄像头供电基本正常。
- PWDN/RESET 至少不是完全错误。

但仍然出现：

```text
NO-SOI - JPEG start marker missing
Failed to get frame: timeout
```

这说明问题仍然集中在 DVP 并口数据采样，而不是传感器识别。

OV5640 模组有晶振，因此没有 XCLK 引脚时应使用：

```text
XCLK_GPIO = -1
XCLK_HZ = 24000000
```

但目前已按用户要求切回 OV2640，所以当前工程配置重新使用：

```text
XCLK_GPIO = GPIO21
XCLK_HZ = 10000000
```

## 摄像头连线重点

当前 OV2640 默认接线：

| 摄像头信号 | ESP32-S3 GPIO |
|---|---:|
| D0 / Y2 | GPIO42 |
| D1 / Y3 | GPIO45 |
| D2 / Y4 | GPIO46 |
| D3 / Y5 | GPIO41 |
| D4 / Y6 | GPIO16 |
| D5 / Y7 | GPIO18 |
| D6 / Y8 | GPIO17 |
| D7 / Y9 | GPIO40 |
| XCLK | GPIO21 |
| PCLK | GPIO15 |
| VSYNC | GPIO38 |
| HREF / HSYNC | GPIO39 |
| SIOD / SDA | GPIO1 |
| SIOC / SCL | GPIO2 |
| PWDN | GPIO47 |
| RESET / RST | 不接 GPIO，硬件拉高或接 EN |
| GND | GND |
| VCC | 3.3V |

注意：

- `NC` 表示 No Connect，不接。
- 如果摄像头模组自带晶振且没有 XCLK/MCLK/XVCLK，引脚不用接 GPIO21。
- 如果使用 OV2640，通常需要 XCLK，由 ESP32-S3 GPIO21 输出。

## 下一步排查顺序

优先级从高到低：

1. 使用 OV2640 低速稳定配置重新烧录。
2. 串口确认：

```text
camera sensor=OV2640 pid=0x0026 support_jpeg=1
camera ready ... frame=QVGA format=JPEG xclk_hz=10000000 pclk_div=16 fb_count=1
```

3. 如果仍然 `NO-SOI`，检查 D0-D7 是否严格对应：

```text
Y2/D0 -> GPIO42
Y3/D1 -> GPIO45
Y4/D2 -> GPIO46
Y5/D3 -> GPIO41
Y6/D4 -> GPIO16
Y7/D5 -> GPIO18
Y8/D6 -> GPIO17
Y9/D7 -> GPIO40
```

4. 检查 PCLK、HREF、VSYNC：

```text
PCLK  -> GPIO15
VSYNC -> GPIO38
HREF  -> GPIO39
```

5. 缩短并口线，尤其是 PCLK 和 D0-D7。
6. 检查摄像头供电和 GND 是否可靠。
7. 试验 `CONFIG_VISION_NODE_CAMERA_PCLK_INVERT=y`。
8. 稳定后再逐步提速：

```text
PCLK_DIV 16 -> 12 -> 8
QVGA -> VGA
XCLK 10MHz -> 20MHz
```

每次只改一个变量，连续运行几分钟确认无 `NO-SOI` 后再进入下一步。

## 比赛展示策略

不要把核心卖点放在“ESP32-S3 本地复杂视觉 AI”上，而应强调：

- 端侧摄像头节点稳定采集。
- PC 边缘网关实时处理视频。
- 多模态大模型进行水箱状态诊断。
- MQTT 回传主控板显示。
- 主控板本地安全规则最终裁决。

这样更接近参考项目的真实架构，也更容易做出清晰、高帧率、可演示的系统效果。
