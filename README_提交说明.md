# 智慧循环水养殖监测终端 - 重点代码提交说明

本压缩包为项目重点代码归档，面向官方评审/代码审查使用。

## 包含内容

- `Fisheries/`: 主控板 ESP32-S3 固件源码，包括传感器采集、继电器控制、LVGL UI、MQTT/HTTP 通信、语音播放等核心组件。
- `Fisheries/cloud_adapter/`: PC 侧云端适配脚本，包括 MQTT Agent、语音网关、视觉流服务等核心 Python 代码。
- `Fisheries/Mini Program/`: 微信小程序端源码。
- `voice_node_custom_pcb/`: 定制 PCB 语音/视觉节点 ESP-IDF 源码，包括 INMP441 采音、NS4168 播放、WebSocket、摄像头/视觉节点代码。
- `code24_yolov8/`: PC 端 YOLO 训练、推理、UI 和集成脚本。
- `docs/` 与项目内 `docs/`: 关键方案说明文档。

## 已排除内容

- 构建产物: `build/`
- Git 和 IDE 缓存: `.git/`, `.vscode/`, `.idea/`
- Python 缓存和虚拟环境: `__pycache__/`, `.venv/`
- 密钥配置: `.env`
- 大体积数据/模型/运行结果: 数据集、训练输出、推理输出、`.pt` 权重文件、视频/图片样本
- 本机私有配置: `project.private.config.json`, `sdkconfig`, `sdkconfig.old`

## 还原说明

ESP-IDF 工程可使用 `sdkconfig.defaults` 作为基础配置，再按实际 WiFi、MQTT、API Key 等环境重新配置。

