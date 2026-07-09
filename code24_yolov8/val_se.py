# -*- coding: utf-8 -*-

from pathlib import Path

import torch
from ultralytics import YOLO


ROOT = Path(__file__).resolve().parent
DATA_YAML = ROOT / "config" / "traindata.yaml"
MODEL_PATH = ROOT.parent / "Fisheries" / "cloud_adapter" / "models" / "fish3_se_best.pt"


if __name__ == "__main__":
    device = "cuda:0" if torch.cuda.is_available() else "cpu"

    model = YOLO(str(MODEL_PATH))
    metrics = model.val(
        data=str(DATA_YAML),
        imgsz=640,
        batch=4,
        workers=0,
        conf=0.001,
        iou=0.6,
        device=device,
        project=str(ROOT / "runs" / "val"),
        name="fish3_se",
        split="val",
    )
    print(metrics)
