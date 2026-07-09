# 基于 OV2640 的鱼体/水质图像识别（边缘 AI）方案

> 适用板型：Custom PCB (ESP32-S3-WROOM-1-N16R8)，板载 OV2640 摄像头接口
> 编写日期：2026-06-28

---

## 1. 硬件基础

### 1.1 现有摄像头接口（原理图 P3 — AI视觉模块 MOSSFIT_1）

| 信号 | GPIO | 说明 |
|------|------|------|
| CAM_D0 | GPIO42 | 8-bit 并行数据 bit0 |
| CAM_D1 | GPIO45 | bit1 |
| CAM_D2 | GPIO46 | bit2 |
| CAM_D3 | GPIO41 | bit3 |
| CAM_D4 | GPIO15 | bit4 (注: 可能与 PCLK 冲突，需确认) |
| CAM_D5 | GPIO16 | bit5 |
| CAM_D6 | GPIO39 | bit6 |
| CAM_D7 | GPIO21 | bit7 |
| CAM_PCLK | GPIO17 | 像素时钟输入 |
| CAM_VSYNC | GPIO38 | 帧同步 |
| CAM_HREF | GPIO39 | 行参考 (注意: 原理图中 GPIO39 同时标为 CAM_D6 和 CAM_HREF，需核实) |
| CAM_XCLK | GPIO? | 主时钟输出 (需确认 — 可能是 GPIO20 或专用引脚) |
| CAM_PWDN | GPIO47 | 摄像头休眠（0=正常工作, 1=休眠） |
| CAM_RST | GPIO? | 摄像头复位（0=复位, 1=正常） |
| I2C_SDA | GPIO01 | SCCB 配置 |
| I2C_SCL | GPIO02 | SCCB 配置 |

**摄像头型号**: OV2640 (200万像素, UXGA 1600×1200, 支持 JPEG/YUV/RGB 输出)

**⚠️ 待确认事项**:
1. GPIO15/39 有多功能标注，需对照 PCB 实物确认实际连接
2. OV2640 的 XCLK 主时钟引脚 — 需要确认是否已接
3. CAM_D4~D7 的 GPIO 分配是否与原理图完全一致

### 1.2 MCU 资源评估

| 资源 | 规格 | 对视觉任务是否够用 |
|------|------|-------------------|
| CPU | Xtensa LX7 双核 240MHz | 勉强：图像处理需大量计算 |
| SRAM | 512KB 内部 | 紧张：160×120 JPEG ≈ 6KB，但模型权重需 PSRAM |
| PSRAM | 8MB Octal | 充足：可存放轻量模型 + 帧缓冲 |
| Flash | 16MB | 充足：模型文件 ~1-3MB |
| SIMD | ESP32-S3 有向量指令 | 可加速卷积/矩阵运算 |

---

## 2. 方案对比

| 方案 | 算力 | 延迟 | 精度 | 难度 | 推荐场景 |
|------|------|------|------|------|----------|
| **A: 云端推理** | 无限制 | 500ms-3s | 高 | 低 | 原型验证、非实时场景 |
| **B: ESP32-S3 本地推理 (TFLite)** | ~0.5 GOPs | 100-500ms | 中 | 中 | 实时鱼体检测、颜色分类 |
| **C: 混合模式 (推荐)** | 弹性 | 50ms-3s | 高 | 中 | 边缘快速检测 + 云端精细分析 |

### 2.1 方案 A: 纯云端推理（最简单）

```
OV2640 → ESP32-S3 → JPEG 压缩 → MQTT/HTTP → PC/云端 AI → 结果回传
```

**流程**:
1. ESP32-S3 每 5-10 秒拍一张照片
2. JPEG 压缩后通过 MQTT (最大 256KB payload) 或 HTTP POST 上传
3. PC 端 Python 接收 → 调用 Qwen-VL/DashScope 多模态模型
4. AI 返回分析结果 → MQTT → ESP32 主控板 → LVGL 显示 + 语音播报

**优点**: 零本地算力开销，模型可随时升级，分析能力强。
**缺点**: 依赖网络，延迟较高（1-3秒），每张图需传输 10-50KB。

### 2.2 方案 B: ESP32-S3 纯边缘推理（最硬核）

```
OV2640 → ESP32-S3 → 图像预处理 → TFLite 模型推理 → 本地结果输出
```

**可选模型**:

| 模型 | 输入尺寸 | 参数量 | Flash | 推理时间 | 用途 |
|------|---------|--------|-------|---------|------|
| MobileNetV1 0.25x | 96×96×3 | ~200K | ~800KB | ~150ms | 鱼体二分类（正常/异常） |
| MobileNetV2 0.35x | 96×96×3 | ~400K | ~1.5MB | ~300ms | 鱼体多分类（品种/体色） |
| YOLO-Fastest | 192×192×3 | ~250K | ~1MB | ~400ms | 鱼体检测 + 框出位置 |
| 自训练轻量 CNN | 64×64×1 | ~50K | ~300KB | ~50ms | 水质颜色分类（比色卡） |

**ESP32-S3 TFLite 部署步骤**:

```bash
# 1. 安装 ESP-IDF 的 TFLite Micro 组件
cd voice_node_custom_pcb
idf.py add-dependency "esp-tflite-micro"  # 或手动 clone

# 2. 训练模型 (PC 端 Python)
#    - 收集鱼体/水质图片数据集 (建议 500-2000 张)
#    - 标注：正常/异常/品种/颜色等级
#    - 训练 → TensorFlow Lite 量化 (int8)
#    - 导出 .tflite → 转 .cc 数组嵌入固件

# 3. 固件中调用
```

**核心代码框架** (esp_camera + TFLite):

```c
// camera_task.c — OV2640 拍照 + TFLite 推理
#include "esp_camera.h"
#include "tensorflow/lite/micro/micro_interpreter.h"

// OV2640 引脚配置 (来自原理图)
static camera_config_t cam_cfg = {
    .pin_pwdn  = 47,   // CAM_PWDN
    .pin_reset = -1,   // CAM_RST (if wired, set GPIO)
    .pin_xclk  = 20,   // CAM_XCLK (待确认)
    .pin_d0    = 42,
    .pin_d1    = 45,
    .pin_d2    = 46,
    .pin_d3    = 41,
    .pin_d4    = 15,
    .pin_d5    = 16,
    .pin_d6    = 39,
    .pin_d7    = 21,
    .pin_pclk  = 17,
    .pin_vsync = 38,
    .pin_href  = 39,   // ⚠️ 与 D6 冲突，待确认
    .pin_sccb_sda = 1, // I2C_SDA
    .pin_sccb_scl = 2, // I2C_SCL

    .xclk_freq_hz = 10000000,  // 10 MHz
    .ledc_timer   = LEDC_TIMER_0,
    .ledc_channel = LEDC_CHANNEL_0,
    .pixel_format  = PIXFORMAT_JPEG,  // 或 PIXFORMAT_RGB565
    .frame_size    = FRAMESIZE_QQVGA, // 160×120 (足够模型输入)
    .jpeg_quality  = 12,              // 0-63, 越小质量越高
    .fb_count      = 2,
};

// 图像预处理: 缩放到模型输入尺寸
void preprocess(camera_fb_t *fb, int8_t *input_tensor) {
    // 从 JPEG 解码 → 缩放 96×96 → RGB → int8 归一化
    // 使用 ESP32-S3 ESP-NN 加速
}

// 推理
void ai_infer(void) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) return;

    preprocess(fb, model_input);
    interpreter->Invoke();

    // 读取输出
    float *output = interpreter->output(0)->data.f;
    int class_id = argmax(output);  // 0=正常, 1=异常

    ESP_LOGI("camera", "AI result: class=%d, confidence=%.2f",
             class_id, output[class_id]);

    esp_camera_fb_return(fb);
}
```

### 2.3 方案 C: 混合模式（推荐）

```
OV2640 → ESP32-S3 轻量检测 (100ms)
  ├── [正常] → 不上传，节省流量
  └── [异常/不确定] → JPEG上传 → DashScope Qwen-VL 精细分析 → 播报
```

**策略**:
- 边缘侧做「快筛」：判断画面是否正常/是否有异常
- 置信度 > 0.85 → 直接本地结果
- 置信度 < 0.85 或判断为「异常」→ 上传云端二次确认
- 云端可做：鱼体测量（体长估算）、品种细分、病变识别

---

## 3. 具体应用场景

### 3.1 鱼体图像识别

| 检测目标 | 方法 | 所需数据 |
|----------|------|----------|
| 鱼体计数 | MobileNet-SSD / YOLO-Fastest | 500张标注框 |
| 品种分类 | MobileNetV2 分类 | 每种 200张 |
| 体长估算 | 传统CV（轮廓检测 + 参照物比例） | 无需训练 |
| 体色异常 | 颜色直方图 + 阈值 | 正常样本 100张 |
| 游动行为异常 | 帧间差分 + 轨迹分析 | 正常视频 10段 |
| 死鱼检测 | 运动检测（>N秒无位移 = 死亡预警） | 无需训练 |

### 3.2 水质图像识别

| 检测目标 | 方法 | 说明 |
|----------|------|------|
| 水色浑浊度 | 图像方差/熵值 | 清水 vs 浑浊水在频域差异大 |
| 水色等级 | 比色卡模板匹配 | 打印6级比色卡贴在缸壁上 |
| 水面泡沫 | 白色像素比 + 纹理分析 | 泡沫=异常蛋白质浓度 |
| 藻类爆发 | 绿色通道占比 | 绿色像素比 > 阈值 = 藻类 |
| 油膜识别 | 彩虹纹理检测 | 水面七彩反光 = 油膜 |

### 3.3 水质比色卡方案（最可靠）

在鱼缸内壁贴一张标准比色卡（白色/浅灰/浅黄/浅绿/棕色），摄像头对着比色卡拍照，ESP32-S3 用颜色直方图距离判断水色等级：

```
比色卡位置在图像左下角 (x: 0-40, y: 120-160)
→ 裁剪 ROI → 计算 RGB 均值 → 与预设6级阈值比较 → 输出水色等级 0-5
```

这个方案不需要深度学习，纯传统 CV，ESP32-S3 完全够用。

---

## 4. 实施路线图

### Phase 1: 摄像头驱动验证 (1-2天)

- [ ] 对照 PCB 实物确认 OV2640 每个引脚的 GPIO 映射
- [ ] 确认 XCLK 主时钟引脚（需要 10-24MHz 输出）
- [ ] 解决 GPIO39 多功能冲突 (CAM_D6 vs CAM_HREF)
- [ ] `esp_camera` 组件初始化 → 拍照 → 串口输出 JPEG 大小
- [ ] WebSocket/MQTT 上传 JPEG 到 PC

### Phase 2: 云端验证 (2-3天)

- [ ] PC Python 接收 JPEG → DashScope Qwen-VL 调用
- [ ] Prompt: "分析这张鱼缸照片：几条鱼、鱼体是否正常、水色等级(0-5)"
- [ ] 结果回传 MQTT → 主控板 LVGL 显示
- [ ] 确定哪些场景适合边缘推理 vs 云端推理

### Phase 3: 边缘推理 (1-2周)

- [ ] 收集 500+ 张实际场景图片 (正常/异常)
- [ ] PC 端训练 MobileNetV2 或 YOLO-Fastest
- [ ] int8 量化 → 转换 TFLite Micro 格式
- [ ] 部署到 ESP32-S3，测试推理速度和精度
- [ ] 优化: ESP-NN 加速 + DMA 图像搬运

### Phase 4: 混合模式联调 (1周)

- [ ] 边缘快筛 + 云端精细分析完整链路
- [ ] 低置信度自动上传机制
- [ ] 定时自动拍照 (5-30min 间隔)
- [ ] 异常触发拍照 (传感器告警时拍一张)
- [ ] 历史图像存储 (TF卡 / 云端)

---

## 5. 关键技术点

### 5.1 ESP32-S3 资源节省策略

1. **JPEG 直出**: OV2640 自带 JPEG 编码器，不要用 RGB565 → 软件编码
2. **QQVGA (160×120)**: 足够 MobileNetV2 输入，不要拍 UXGA
3. **帧缓冲复用**: `fb_count=2` 即可，不要 4
4. **模型量化**: 必须 int8，float32 模型在 ESP32-S3 上慢 3-5 倍
5. **DMA 搬运**: 图像数据用 DMA 从 DVP 搬到 PSRAM，释放 CPU

### 5.2 与主控板的通信

```
Custom PCB (摄像头)
    │
    │ MQTT fisheries/fishery-001/event
    │ {"type":"camera_ai","result":"fish_abnormal","conf":0.92}
    ▼
主控板 ESP32-S3 (LVGL)
    │ 语音播报: "检测到鱼体异常，请注意"
    ▼
PC aqua_agent_adapter.py
    │ AI 二次诊断
    ▼
DashScope Qwen-VL / Qwen-Flash
```

### 5.3 训练数据采集建议

- 用同一块板子的 OV2640 在鱼缸实际环境拍摄（统一光照、角度）
- 每个类别至少 200 张
- 数据增强：水平翻转、亮度 ±20%、对比度 ±15%、旋转 ±10°
- 标注工具：LabelImg (检测框) 或文件夹分类 (分类)

---

## 6. 总结

| 维度 | 评估 |
|------|------|
| **硬件可行性** | ✅ OV2640 接口已焊接，ESP32-S3 + 8MB PSRAM 可跑轻量模型 |
| **实时性** | ✅ 边缘推理 < 500ms，满足水产养殖场景（分钟级决策） |
| **精度** | ⚠️ 轻量模型 ~85-90% Top-1，需云端兜底 |
| **数据需求** | ⚠️ 需采集实际场景 500-2000 张标注图片 |
| **开发周期** | 3-4 周 (含数据采集和模型训练) |
| **比赛加分** | ✅✅✅ 边缘 AI 是大赛亮点，差异化明显 |
# Current implemented v1 (2026-06-30)

The custom PCB firmware now includes an ESP32-S3 local vision node for the
competition demo path.

Implemented behavior:

- OV2640 capture is integrated through `esp32-camera`.
- The default bring-up path is JPEG WebSocket streaming for browser preview
  and real tank image collection.
- Browser preview is served by `Fisheries/cloud_adapter/vision_stream_server.py`.
- The local RGB565 rule inference path is kept in firmware, but the camera
  uses JPEG while `VIDEO_STREAM_ENABLE=y`.
- Results are published to MQTT:
  - `fisheries/fishery-001/vision/state`
  - `fisheries/fishery-001/vision/event`
  - `fisheries/fishery-001/agent/history` for main-board log display
- The main board subscribes to `vision/event` and appends non-normal events
  to the LVGL log.
- ESP-DL model fields are reserved as `model_class` and `model_confidence`;
  the first demo version intentionally uses deterministic local rules until
  a real tank dataset and quantized model are available.

Important hardware defaults:

- XCLK defaults to GPIO21.
- HREF defaults to GPIO39.
- D0-D7 default to GPIO42/45/46/41/16/18/17/40.
- PCLK defaults to GPIO15, VSYNC to GPIO38, PWDN to GPIO47.
- If your PCB routes XCLK or HREF differently, change
  `Vision Node -> OV2640 Camera Pins` in VSCode ESP-IDF menuconfig before
  flashing.

Validation checklist:

- Start PC preview: `python Fisheries/cloud_adapter/vision_stream_server.py`.
- Open browser: `http://127.0.0.1:8081/`.
- Camera init log: `OV2640 camera ready`.
- Video log: `video frame=... bytes=... ws=1`.
- MQTT configured log: `MQTT connected`.
- Main board receives non-normal visual events as `VISION watch/alarm ...`.
