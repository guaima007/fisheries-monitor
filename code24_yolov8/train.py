# -*- coding: utf-8 -*-

import os
import shutil
import warnings

import torch
from ultralytics import YOLO

warnings.filterwarnings("ignore", category=UserWarning)


if __name__ == "__main__":
    data_path = os.path.join("config", "traindata.yaml")
    device = "cuda:0" if torch.cuda.is_available() else "cpu"

    # Use YOLOv8s pretrained weights for the first Fisheries demo model.
    # Change to "yolov8n.pt" if the PyQt demo needs higher FPS.
    model = YOLO("yolov8s.pt")
    run_name = "fish3_yolov8s"

    model.train(
        data=data_path,
        imgsz=640,
        epochs=120,
        batch=4,
        workers=0,
        device=device,
        optimizer="SGD",
        project="runs/train",
        name=run_name,
    )

    best_pt = os.path.join("runs", "train", run_name, "weights", "best.pt")
    gateway_model = os.path.join("..", "Fisheries", "cloud_adapter", "models", "fish3_best.pt")
    if os.path.exists(best_pt):
        os.makedirs(os.path.dirname(gateway_model), exist_ok=True)
        shutil.copy2(best_pt, gateway_model)
        print(f"[fish3] copied best model to {gateway_model}")
    else:
        print(f"[fish3] training finished but best.pt was not found at {best_pt}")
