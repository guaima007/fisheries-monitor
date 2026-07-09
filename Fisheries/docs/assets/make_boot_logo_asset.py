from pathlib import Path
import struct

from PIL import Image


SRC = Path(r"C:\Users\45758\Desktop\af73e00bb3ca4f71b961e90e166db385.png")
OUT_DIR = Path(__file__).resolve().parent
OUT_W = 286
OUT_H = 62
BG_RGB = (0x06, 0x11, 0x1E)


def image_pixels(img: Image.Image):
    if hasattr(img, "get_flattened_data"):
        return img.get_flattened_data()
    return img.getdata()


def fit_logo(src: Image.Image) -> Image.Image:
    src = src.convert("RGBA")
    scale = min(OUT_W / src.width, OUT_H / src.height)
    new_w = max(1, round(src.width * scale))
    new_h = max(1, round(src.height * scale))
    resample = getattr(Image, "Resampling", Image).LANCZOS
    logo = src.resize((new_w, new_h), resample)

    canvas = Image.new("RGBA", (OUT_W, OUT_H), (*BG_RGB, 255))
    canvas.alpha_composite(logo, ((OUT_W - new_w) // 2, (OUT_H - new_h) // 2))

    pixels = []
    for r, g, b, a in image_pixels(canvas):
        if a < 255:
            r = (r * a + BG_RGB[0] * (255 - a)) // 255
            g = (g * a + BG_RGB[1] * (255 - a)) // 255
            b = (b * a + BG_RGB[2] * (255 - a)) // 255
        if r < 10 and g < 10 and b < 10:
            r, g, b = BG_RGB
        pixels.append((r, g, b, 255))
    canvas.putdata(pixels)
    return canvas.convert("RGB")


def write_lvgl_rgb565_bin(img: Image.Image, path: Path) -> None:
    # LVGL v8 binary image header:
    # cf:5, always_zero:3, reserved:2, w:11, h:11 on little-endian targets.
    lv_img_cf_true_color = 4
    header = lv_img_cf_true_color | (OUT_W << 10) | (OUT_H << 21)

    data = bytearray()
    for r, g, b in image_pixels(img):
        rgb565 = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
        data.extend(struct.pack("<H", rgb565))

    path.write_bytes(struct.pack("<I", header) + data)


def main() -> None:
    img = fit_logo(Image.open(SRC))
    png_path = OUT_DIR / "competition_logo_286x62.png"
    bin_path = OUT_DIR / "competition_logo.bin"

    img.save(png_path)
    write_lvgl_rgb565_bin(img, bin_path)

    print(f"PNG: {png_path} ({png_path.stat().st_size} bytes)")
    print(f"BIN: {bin_path} ({bin_path.stat().st_size} bytes)")
    print("SD card target: /sdcard/ui/competition_logo.bin")


if __name__ == "__main__":
    main()
