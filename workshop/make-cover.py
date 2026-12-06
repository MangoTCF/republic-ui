#!/usr/bin/env python3
"""Draw the Republic UI Workshop cover at 1280x1280."""
from pathlib import Path
import subprocess

from PIL import Image, ImageDraw, ImageFont

image = Image.new("RGB", (1280, 1280), "#252c2c")
draw = ImageDraw.Draw(image)
accent = "#c97b5d"
paper = "#f6ede0"
muted = "#8a9999"
font = subprocess.check_output(
    ["fc-match", "-f", "%{file}", "DejaVu Sans:style=Bold"], text=True
).strip()

draw.rectangle((54, 54, 1224, 1224), outline=accent, width=4)
draw.rectangle((54, 54, 1224, 78), fill=accent)
draw.text((128, 154), "WORKERS & RESOURCES MODS", font=ImageFont.truetype(font, 44), fill=accent)
draw.multiline_text((123, 278), "Republic\nUI", spacing=0,
                    font=ImageFont.truetype(font, 136), fill=paper)

# Compatibility and modding badges alongside "UI".
badge_font = ImageFont.truetype(font, 32)
sub_font = ImageFont.truetype(font, 21)
for bx, col, title, sub in (
    (360, "#cfa366", "PANEL FOUNDRY", "COMPATIBLE"),
    (770, "#8fbab1", "MODDING API", "C-ABI SERVICE"),
):
    draw.rounded_rectangle((bx, 456, bx + 382, 550), radius=14, fill="#1d2323", outline=col, width=5)
    draw.rounded_rectangle((bx + 15, 474, bx + 27, 532), radius=4, fill=col)
    draw.text((bx + 44, 472), title, font=badge_font, fill=paper)
    draw.text((bx + 44, 512), sub, font=sub_font, fill=col)

# Schematic of the replacement UI: top bar, left rail, inspector window, and gauge dial.
draw.rectangle((130, 680, 1140, 722), outline=accent, width=6)
draw.rectangle((130, 742, 210, 1020), outline=accent, width=6)
for y in (764, 814, 864, 914, 964):
    draw.rectangle((150, y, 190, y + 32), fill=accent)

draw.rectangle((240, 742, 760, 1020), outline=paper, width=6)
draw.rectangle((240, 742, 760, 788), fill=accent)
for y in (816, 856, 896, 936):
    draw.line((272, y, 610 if y != 936 else 480, y), fill=muted, width=10)
draw.rectangle((272, 966, 728, 994), outline=accent, width=4)
draw.rectangle((276, 970, 580, 990), fill=accent)

# Circular gauge on the right.
cx, cy, r = 950, 880, 128
draw.ellipse((cx - r, cy - r, cx + r, cy + r), outline=accent, width=8)
draw.arc((cx - r + 22, cy - r + 22, cx + r - 22, cy + r - 22), 150, 390, fill=paper, width=8)
draw.line((cx, cy, cx + 66, cy - 54), fill=accent, width=10)
draw.ellipse((cx - 14, cy - 14, cx + 14, cy + 14), fill=paper)

draw.text((128, 1092), "TesmioLoader  ·  Game 1.2.0.9", font=ImageFont.truetype(font, 44), fill=accent)
image.save(Path(__file__).with_name("previewimage.png"), optimize=True)
