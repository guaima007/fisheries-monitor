# ESP32-S3 ESP-DL Fish Model Migration

Current status:

- V1 fish detection runs on the PC edge gateway with Ultralytics YOLO.
- The firmware contains a compile-time `vision_model` interface stub.
- No `.espdl` model is bundled yet, so `vision_model_is_available()` returns
  `false`.

V2 minimum target:

- Train a compact single-class `fish` detector and export it to ESP-DL.
- Input size should start at 224x224.
- Output answers only `fish_present`, not exact species or exact count.
- The PC YOLO path remains the official competition path for three-class
  detection.

Reason:

- ESP32-S3 can run a tiny detector, but the board-side model should be a
  network-failure fallback.
- A single-class detector is smaller and more tolerant of quantization than a
  three-class fish-color detector.

Firmware output should keep the same MQTT JSON shape as V1:

- `type=fish_detection`
- `fish_count`
- `classes_seen`
- `detections`
- `risk_level`
- `reason`

Additional board-side fields:

- `edge_fallback=true`
- `model_backend="esp-dl"`
- `fish_present=true/false`

Integration points:

- Put ESP-DL initialization in `vision_model_init()`.
- Put RGB565/YUV preprocessing and inference in `vision_model_infer_rgb565()`.
- Keep a confidence threshold of `0.60`.
- Require three consistent frames before publishing a non-normal event.

Do not place the PC `fish3_best.pt` file in firmware. Train and validate V1
first, then export or retrain a smaller quantized model for ESP-DL.

Dataset helper:

```powershell
cd E:\software_prj\esp_prj
D:\Python38\python.exe .\voice_node_custom_pcb\tools\espdl_fish\make_fish_presence_dataset.py --clean
```

See:

```text
voice_node_custom_pcb/tools/espdl_fish/README.md
```
