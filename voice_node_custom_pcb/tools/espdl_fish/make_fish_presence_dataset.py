#!/usr/bin/env python3
"""Convert the existing 3-class fish YOLO dataset to a 1-class fish dataset."""

from __future__ import annotations

import argparse
import shutil
from pathlib import Path


IMAGE_EXTS = {".jpg", ".jpeg", ".png", ".bmp"}


def convert_label(src_label: Path, dst_label: Path) -> int:
    if not src_label.exists():
        dst_label.parent.mkdir(parents=True, exist_ok=True)
        dst_label.write_text("", encoding="utf-8")
        return 0

    converted = []
    for raw in src_label.read_text(encoding="utf-8").splitlines():
        parts = raw.strip().split()
        if len(parts) < 5:
            continue
        parts[0] = "0"
        converted.append(" ".join(parts[:5]))

    dst_label.parent.mkdir(parents=True, exist_ok=True)
    dst_label.write_text("\n".join(converted) + ("\n" if converted else ""), encoding="utf-8")
    return len(converted)


def convert_split(src_root: Path, dst_root: Path, split: str) -> tuple[int, int]:
    src_images = src_root / "images" / split
    src_labels = src_root / "labels" / split
    dst_images = dst_root / "images" / split
    dst_labels = dst_root / "labels" / split

    if not src_images.exists():
        raise FileNotFoundError(f"missing source image directory: {src_images}")

    image_count = 0
    box_count = 0
    dst_images.mkdir(parents=True, exist_ok=True)
    dst_labels.mkdir(parents=True, exist_ok=True)

    for src_image in sorted(src_images.iterdir()):
        if not src_image.is_file() or src_image.suffix.lower() not in IMAGE_EXTS:
            continue
        shutil.copy2(src_image, dst_images / src_image.name)
        box_count += convert_label(src_labels / f"{src_image.stem}.txt", dst_labels / f"{src_image.stem}.txt")
        image_count += 1

    return image_count, box_count


def write_yaml(dst_root: Path) -> None:
    text = "\n".join(
        [
            f"path: {dst_root.as_posix()}",
            "train: images/train",
            "val: images/val",
            "test: images/val",
            "",
            "names:",
            "  0: fish",
            "",
        ]
    )
    (dst_root / "fish_presence.yaml").write_text(text, encoding="utf-8")
    (dst_root / "classes.txt").write_text("fish\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--src", default=r"E:\software_prj\esp_prj\dataset\fish3")
    parser.add_argument("--dst", default=r"E:\software_prj\esp_prj\dataset\fish_presence")
    parser.add_argument("--clean", action="store_true")
    args = parser.parse_args()

    src_root = Path(args.src)
    dst_root = Path(args.dst)
    if args.clean and dst_root.exists():
        shutil.rmtree(dst_root)

    totals = {}
    for split in ("train", "val"):
        totals[split] = convert_split(src_root, dst_root, split)
    write_yaml(dst_root)

    print(f"source: {src_root}")
    print(f"output: {dst_root}")
    for split, (images, boxes) in totals.items():
        print(f"{split}: images={images}, boxes={boxes}")
    print(f"yaml: {dst_root / 'fish_presence.yaml'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
