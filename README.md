# Fisheries 智慧循环水养殖监测终端

基于 ESP32-S3 的水产养殖监测与控制系统，面向循环水养殖场景实现水质采集、设备联动、本地触屏控制、云端诊断、语音交互和边缘视觉扩展。

## 系统架构

```text
INMP441 -> ESP32-S3 语音节点 -> WebSocket PCM -> PC voice_gateway.py -> DashScope ASR
                                                                          |
ADS1115 / DS18B20 -> ESP32-S3 主控板 <- MQTT <- EMQX Cloud <- aqua_agent_adapter.py -> Qwen
                         |
                  继电器 + LVGL 触摸屏 + PCM5101 语音播报
```

## 目录说明

- `Fisheries/`: 主控板 ESP-IDF 工程，包含传感器采集、继电器控制、LVGL UI、MQTT/HTTP 通信和语音播报。
- `Fisheries/cloud_adapter/`: PC 侧云端适配脚本，包含 MQTT Agent、语音网关、视觉流服务等 Python 代码。
- `Fisheries/Mini Program/`: 微信小程序端源码。
- `voice_node_custom_pcb/`: 定制 PCB 语音/视觉节点 ESP-IDF 工程。
- `code24_yolov8/`: PC 端 YOLO 训练、推理、UI 和系统集成脚本。
- `docs/` 与 `Fisheries/docs/`: 架构设计、演示运行和边缘视觉方案文档。

## 快速开始

主控板固件:

```powershell
cd Fisheries
idf.py build
idf.py -p COMx flash monitor
```

定制 PCB 语音/视觉节点:

```powershell
cd voice_node_custom_pcb
idf.py build
idf.py -p COMx flash monitor
```

云端适配脚本:

```powershell
cd Fisheries/cloud_adapter
python -m venv .venv
.\.venv\Scripts\Activate.ps1
pip install -r requirements.txt
Copy-Item .env.example .env
```

然后在 `.env` 中填写 EMQX Cloud、DashScope 等运行时配置。

## 开源前隐私说明

本仓库不应提交真实 WiFi 密码、MQTT 密码、DashScope API Key、飞书机器人密钥、`sdkconfig`、`.env`、训练权重和运行输出。请使用:

- `Fisheries/sdkconfig.defaults`
- `Fisheries/cloud_adapter/.env.example`
- `Fisheries/Mini Program/README.md`

作为公开配置模板，在本地环境中另行填写真实凭据。

## 许可证

本项目以 MIT License 开源，详见 `LICENSE`。

