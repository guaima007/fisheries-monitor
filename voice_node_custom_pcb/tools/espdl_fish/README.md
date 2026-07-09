# ESP-DL Fish Presence Model

Goal: build a tiny board-side fallback model for `voice_node_custom_pcb`.

The PC YOLO model remains the main demo path. This ESP-DL model only answers a
minimum offline question:

```text
fish present: yes/no
```

Use one class:

```text
0 fish
```

This is intentionally smaller and more robust than running the three PC classes
on ESP32-S3.

## 1. Build The Single-Class Dataset

Run from the repo root:

```powershell
cd E:\software_prj\esp_prj
D:\Python38\python.exe .\voice_node_custom_pcb\tools\espdl_fish\make_fish_presence_dataset.py --clean
```

Output:

```text
E:\software_prj\esp_prj\dataset\fish_presence
E:\software_prj\esp_prj\dataset\fish_presence\fish_presence.yaml
```

The script copies the existing `dataset\fish3` images and rewrites every YOLO
label class id to `0`.

## 2. Train A Tiny Detector

Use Espressif's official `esp-detection` / `ESPDet-Pico` flow, targeting
ESP32-S3 and 224x224 input first.

Recommended target:

```text
ESPDet-Pico 224x224
classes: fish
target chip: esp32s3
```

Why 224x224:

- It is small enough for ESP32-S3.
- Espressif publishes ESP32-S3 performance around 126 ms for ESPDet-Pico
  224x224, enough for a network-failure fallback.

## 3. Export To ESP-DL

Export the trained model to:

```text
fish_presence_224.espdl
```

Use Espressif's ESP-PPQ / ESP-DL export step with:

```text
target = esp32s3
```

Do not put the PC `fish3_best.pt` into firmware. It is too large and not the
right format.

## 4. Firmware Integration Target

The existing firmware already has this interface:

```text
main/vision_model.h
main/vision_model.c
```

Integration plan after `fish_presence_224.espdl` exists:

1. Add `espressif/esp-dl` to `main/idf_component.yml`.
2. Embed the first model as app `.rodata`.
3. Add model loading in `vision_model_init()`.
4. Add RGB565/YUV preprocessing and inference in `vision_model_infer_rgb565()`.
5. Publish the same MQTT fields as the PC YOLO path.

Use `.rodata` first because this project already has a `model` partition used
by ESP-SR WakeNet resources. ESP-DL can also load from a flash partition, but
the official partition example uses a `data, spiffs` model partition. Do not
reuse the current WakeNet model partition until we intentionally redesign the
partition table.

Expected MQTT payload:

```json
{
  "type": "fish_detection",
  "edge_fallback": true,
  "model_backend": "esp-dl",
  "fish_count": 0,
  "fish_present": false,
  "classes_seen": [],
  "risk_level": "alarm",
  "reason": "edge fallback: no fish detected"
}
```

For a first board demo, use:

```text
fish_count = fish_present ? 1 : 0
```

Do not claim exact fish quantity until the detector is validated on the real
tank view.

## 5. ESP-DL RoData Wiring After The Model Exists

Put the exported model here:

```text
voice_node_custom_pcb/main/models/fish_presence_224.espdl
```

Then patch `main/CMakeLists.txt` using the ESP-DL rodata pattern from the
official docs:

```cmake
idf_build_get_property(component_targets __COMPONENT_TARGETS)
if("___idf_espressif__esp-dl" IN_LIST component_targets)
    idf_component_get_property(espdl_dir espressif__esp-dl COMPONENT_DIR)
elseif("___idf_esp-dl" IN_LIST component_targets)
    idf_component_get_property(espdl_dir esp-dl COMPONENT_DIR)
endif()
set(cmake_dir ${espdl_dir}/fbs_loader/cmake)
include(${cmake_dir}/utilities.cmake)
set(embed_files models/fish_presence_224.espdl)

idf_component_register(...)

target_add_aligned_binary_data(${COMPONENT_LIB} ${embed_files} BINARY)
```

Then `vision_model.c` becomes the adapter between this project and the generated
ESP-DL detector wrapper.

## 6. Later Partition Option

If the `.espdl` file becomes too large for the 8MB app partition, add a
separate ESP-DL model partition instead of reusing the WakeNet partition, for
example:

```csv
espdl, data, spiffs, , 2M,
```

Then flash it with ESP-DL's `esptool_py_flash_to_partition` pattern and load by
partition label. This is a second step, not the first demo path.

## Official References

- ESP-DL: https://docs.espressif.com/projects/esp-dl/en/latest/
- ESP-DL YOLO deployment tutorial: https://docs.espressif.com/projects/esp-dl/en/latest/tutorials/how_to_deploy_yolo11n.html
- ESP-Detection: https://github.com/espressif/esp-detection
