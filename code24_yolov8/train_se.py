# -*- coding: utf-8 -*-

import shutil
import warnings
from pathlib import Path

import torch
from ultralytics import YOLO

warnings.filterwarnings("ignore", category=UserWarning)


ROOT = Path(__file__).resolve().parent
DATA_YAML = ROOT / "config" / "traindata.yaml"
SE_MODEL_YAML = ROOT / "ultralytics" / "cfg" / "models" / "v8" / "det_self" / "yolov8s-attention-SE.yaml"
DEPLOY_MODEL = ROOT.parent / "Fisheries" / "cloud_adapter" / "models" / "fish3_se_best.pt"


if __name__ == "__main__":
    device = "cuda:0" if torch.cuda.is_available() else "cpu"

    # Build the SE-attention YOLOv8s model and partially load YOLOv8s pretrained weights.
    # Layers that match are reused; the added SE layers are trained from scratch.
    model = YOLO(str(SE_MODEL_YAML)).load("yolov8s.pt")
    run_name = "fish3_yolov8s_se"

    model.train(
        data=str(DATA_YAML),
        imgsz=640,
        epochs=120,
        batch=4,
        workers=0,
        device=device,
        optimizer="SGD",
        project=str(ROOT / "runs" / "train"),
        name=run_name,
    )

    save_dir = Path(model.trainer.save_dir)
    best_pt = save_dir / "weights" / "best.pt"
    if best_pt.exists():
        DEPLOY_MODEL.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(best_pt, DEPLOY_MODEL)
        print(f"[fish3-se] best model: {best_pt}")
        print(f"[fish3-se] copied to: {DEPLOY_MODEL}")
    else:
        print(f"[fish3-se] training finished but best.pt was not found at {best_pt}")
