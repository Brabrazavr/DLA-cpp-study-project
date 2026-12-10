"""Optional offline PNG conversion of the C++ attachment log (requires Pillow)."""
import argparse
import colorsys
from pathlib import Path

from PIL import Image, ImageDraw

parser = argparse.ArgumentParser()
parser.add_argument("experiment", type=Path)
parser.add_argument("output", type=Path)
parser.add_argument("--width", type=int, default=1920)
parser.add_argument("--height", type=int, default=1080)
args = parser.parse_args()
if not (64 <= args.width <= 7680 and 64 <= args.height <= 7680
        and args.width * args.height <= 40_000_000):
    parser.error("Invalid image dimensions")
rows = args.experiment.read_text(encoding="utf-8").splitlines()
if len(rows) < 4 or rows[0] not in {"DLA_MVP 1", "DLA_MVP 2", "DLA_MVP 3", "DLA_MVP 4", "DLA_MVP 5"} or rows[-1] != "END":
    parser.error("Expected a DLA experiment (versions 1–5)")
points, first_attempt = [(0, 0)], 3
area, sticky = "adaptive-square", False
if rows[0] in {"DLA_MVP 3", "DLA_MVP 4", "DLA_MVP 5"}:
    config = rows[1].split()
    half = int(config[0]) // 2
    sticky = config[9] == "stick"
    area = config[11]
    if rows[0] == "DLA_MVP 3" and area == "half-plane":
        area = "fixed-half-plane"
    if sticky and area == "adaptive-square":
        area = "square"
    label, count = rows[3].split()
    first_attempt = 4 + int(count)
    if label != "SEEDS" or not 4 <= first_attempt < len(rows):
        parser.error("Invalid initial cells")
    points = [tuple(map(int, row.split())) for row in rows[4:first_attempt]]
for row in rows[first_attempt:-1]:
    outcome, _, x, y = row.split()
    if outcome == "attached":
        points.append((int(x), int(y)))
w, h = args.width, args.height
extent = (max(5, max((max(abs(x), abs(y)) for x, y in points), default=0) + 4)
          if area == "adaptive-square" else half + 2)
scale = min(w, h) / (2 * extent + 1)
im = Image.new("RGB", (w, h), "#101827")
draw = ImageDraw.Draw(im)
if area != "adaptive-square":
    r = (half + 0.5) * scale
    left, top, right, bottom = w / 2 - r, h / 2 - r, w / 2 + r, h / 2 + r
    line = max(1, round(0.6 * scale))
    wall = "#4fd1b0" if sticky else "#64748b"
    if area == "circle":
        draw.ellipse((left, top, right, bottom), outline=wall, width=line)
    elif area in {"half-plane", "fixed-half-plane"}:
        if area == "half-plane":
            tip = max((y for _, y in points), default=0)
            upper = min(half, tip + int(config[3]) + int(config[4]))
            top = h / 2 - (upper + 0.5) * scale
        bottom = h / 2 + 0.5 * scale
        draw.rectangle((left, top, right, bottom), outline="#64748b", width=line)
        if sticky:
            draw.line((left, bottom, right, bottom), fill=wall, width=line)
    else:
        draw.rectangle((left, top, right, bottom), outline=wall, width=line)
for i, (x, y) in enumerate(points):
    hue = (220 - 160 * i / max(1, len(points) - 1)) / 360
    rgb = tuple(round(v * 255) for v in colorsys.hls_to_rgb(hue, 0.65, 0.85))
    x0 = round(w / 2 + (x - 0.5) * scale)
    y0 = round(h / 2 - (y + 0.5) * scale)
    draw.rectangle((x0, y0, max(x0, round(x0 + scale) - 1),
                    max(y0, round(y0 + scale) - 1)), fill=rgb)
im.save(args.output)
