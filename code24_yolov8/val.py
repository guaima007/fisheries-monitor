# -*- coding: utf-8 -*-

import os
import torch
from ultralytics import YOLO


if __name__ == "__main__":
    model_path = os.path.join("..", "Fisheries", "cloud_adapter", "models", "fish3_best.pt")
    data_path = os.path.join("config", "traindata.yaml")
    device = "cuda:0" if torch.cuda.is_available() else "cpu"

    model = YOLO(model_path)
    metrics = model.val(
        data=data_path,
        imgsz=640,
        batch=4,
        workers=0,
        conf=0.001,
        iou=0.6,
        device=device,
        project="runs/val",
        name="fish3",
        split="val",
    )
    print(metrics)
