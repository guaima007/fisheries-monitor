# Fisheries Three-Fish Demo Integration

This folder is used as the PC competition display UI for the Fisheries project.

## Camera Source

Default camera source:

```text
http://127.0.0.1:8081/stream.mjpg
```

Start the ESP32 OV2640 preview gateway first:

```powershell
cd E:\software_prj\esp_prj\Fisheries\cloud_adapter
.\start_vision_preview.ps1 -MqttDisable
```

Then start this PyQt UI:

```powershell
cd E:\software_prj\esp_prj\code24_yolov8
python main.py
```

If the ESP32 stream is unavailable, the app falls back to `CONFIG.camera_num`
from `config/configs.yaml`, currently PC camera `0`.

## Model

The UI loads:

```text
E:\software_prj\esp_prj\Fisheries\cloud_adapter\models\fish3_best.pt
```

The expected classes are:

- `fish_black`
- `fish_red_white`
- `fish_yellow`

The old 13-class ornamental fish model is not used for the final demo.

## Training

Put YOLO labels and images under:

```text
E:\software_prj\esp_prj\dataset\fish3
```

Train:

```powershell
cd E:\software_prj\esp_prj\code24_yolov8
python train.py
```

`train.py` copies the best model to the Fisheries gateway model path when
training completes.

## Pre-labeling

Pre-labeling needs a rough fish3 model first. For the first round, manually
label a small seed set, train once, then run:

```powershell
cd E:\software_prj\esp_prj\code24_yolov8
python prelabel_fish3.py --images-dir ..\dataset\fish3\images\train
python prelabel_fish3.py --images-dir ..\dataset\fish3\images\val
```

During collection, keep it watching the training image folder:

```powershell
python prelabel_fish3.py --images-dir ..\dataset\fish3\images\train --watch
```

Always review and correct the generated `.txt` labels before final training.

## MQTT

Set `MQTT.enabled: true` and fill host/user/password in `config/configs.yaml`.
The UI publishes `fish_detection` payloads to:

```text
fisheries/fishery-001/vision/state
fisheries/fishery-001/vision/event
```

The ESP32 main board only logs/announces these events. Pump and aerator control
remain protected by the main board `app_core` safety rules.
