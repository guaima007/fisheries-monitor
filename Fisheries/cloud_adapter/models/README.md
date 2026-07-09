# Vision Models

Place the trained three-fish YOLO model here:

```text
Fisheries/cloud_adapter/models/fish3_best.pt
```

The PC edge gateway loads this file when started with:

```powershell
.\start_vision_preview.ps1 -AiBackend yolo
```

The expected class names are:

- `fish_black`
- `fish_red_white`
- `fish_yellow`

The gateway also accepts common aliases and class IDs `0/1/2`, but exporting the
model with the exact names above keeps the MQTT payload stable.
