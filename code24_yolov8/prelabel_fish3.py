# -*- coding: utf-8 -*-
"""Pre-label Fisheries fish3 images with a YOLO model.

This script writes YOLO-format label files next to the Fisheries dataset:

    images/train/foo.jpg -> labels/train/foo.txt
    images/val/foo.jpg   -> labels/val/foo.txt

Use it after you have at least a rough fish3 model. For the first dataset,
manually label a small seed set, train once, then use this script to accelerate
the next rounds.
"""

from __future__ import annotations

import argparse
import time
from pathlib import Path

from ultralytics import YOLO


FISH_CLASS_TO_ID = {
    "fish_black": 0,
    "fish_red_white": 1,
    "fish_yellow": 2,
}

ALIASES = {
    "0": "fish_black",
    "black": "fish_black",
    "fish_black": "fish_black",
    "1": "fish_red_white",
    "red": "fish_red_white",
    "redwhite": "fish_red_white",
    "red_white": "fish_red_white",
    "fish_red_white": "fish_red_white",
    "2": "fish_yellow",
    "yellow": "fish_yellow",
    "fish_yellow": "fish_yellow",
}

IMAGE_EXTS = {".jpg", ".jpeg", ".png", ".bmp", ".webp"}


def normalize_class(raw_name: object, class_id: int) -> str | None:
    raw = str(raw_name if raw_name is not None else class_id).strip().lower()
    compact = "".join(ch for ch in raw if ch.isalnum() or ch == "_")
    return ALIASES.get(compact) or ALIASES.get(str(class_id))


def label_path_for(image_path: Path, dataset_root: Path) -> Path:
    try:
        rel = image_path.relative_to(dataset_root / "images")
        return dataset_root / "labels" / rel.with_suffix(".txt")
    except ValueError:
        return image_path.with_suffix(".txt")


def yolo_line(class_id: int, xyxy: list[float], width: int, height: int) -> str:
    x1, y1, x2, y2 = xyxy
    x1 = max(0.0, min(float(width), x1))
    x2 = max(0.0, min(float(width), x2))
    y1 = max(0.0, min(float(height), y1))
    y2 = max(0.0, min(float(height), y2))
    cx = ((x1 + x2) / 2.0) / width
    cy = ((y1 + y2) / 2.0) / height
    bw = max(0.0, x2 - x1) / width
    bh = max(0.0, y2 - y1) / height
    return f"{class_id} {cx:.6f} {cy:.6f} {bw:.6f} {bh:.6f}"


def iter_images(images_dir: Path):
    for path in sorted(images_dir.rglob("*")):
        if path.is_file() and path.suffix.lower() in IMAGE_EXTS:
            yield path


def prelabel_image(model: YOLO, image_path: Path, dataset_root: Path, conf: float, overwrite: bool) -> bool:
    out_path = label_path_for(image_path, dataset_root)
    if out_path.exists() and not overwrite:
        return False

    result = model.predict(str(image_path), conf=conf, verbose=False)[0]
    height, width = result.orig_shape
    names = result.names or {}
    lines: list[str] = []

    for box in result.boxes:
        class_id = int(box.cls[0].item())
        raw_name = names.get(class_id, class_id) if isinstance(names, dict) else class_id
        class_name = normalize_class(raw_name, class_id)
        if class_name is None:
            continue
        fish_id = FISH_CLASS_TO_ID[class_name]
        xyxy = [float(v) for v in box.xyxy[0].tolist()]
        lines.append(yolo_line(fish_id, xyxy, width, height))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines) + ("\n" if lines else ""), encoding="utf-8")
    print(f"[prelabel] {image_path.name}: {len(lines)} boxes -> {out_path}")
    return True


def run_once(model: YOLO, images_dir: Path, dataset_root: Path, conf: float, overwrite: bool) -> int:
    count = 0
    for image_path in iter_images(images_dir):
        if prelabel_image(model, image_path, dataset_root, conf, overwrite):
            count += 1
    return count


def main() -> None:
    parser = argparse.ArgumentParser(description="Pre-label fish3 dataset images with a YOLO model")
    parser.add_argument("--model", default="../Fisheries/cloud_adapter/models/fish3_best.pt")
    parser.add_argument("--dataset-root", default="../dataset/fish3")
    parser.add_argument("--images-dir", default="../dataset/fish3/images/train")
    parser.add_argument("--conf", type=float, default=0.35)
    parser.add_argument("--overwrite", action="store_true")
    parser.add_argument("--watch", action="store_true", help="Keep scanning for newly saved images")
    parser.add_argument("--interval", type=float, default=2.0)
    args = parser.parse_args()

    model_path = Path(args.model)
    if not model_path.exists():
        raise SystemExit(f"model not found: {model_path}. Train a seed fish3 model first.")

    model = YOLO(str(model_path))
    dataset_root = Path(args.dataset_root)
    images_dir = Path(args.images_dir)

    if not args.watch:
        changed = run_once(model, images_dir, dataset_root, args.conf, args.overwrite)
        print(f"[prelabel] done, wrote {changed} label file(s)")
        return

    print(f"[prelabel] watching {images_dir}")
    while True:
        run_once(model, images_dir, dataset_root, args.conf, args.overwrite)
        time.sleep(max(0.5, args.interval))


if __name__ == "__main__":
    main()
