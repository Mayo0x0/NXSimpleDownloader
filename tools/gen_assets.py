"""
gen_assets.py - Generate icon.jpg and screenshot.jpg for NX Simple Downloader
Run once: python tools/gen_assets.py
Requires: Pillow  (pip install pillow)
"""

from PIL import Image, ImageDraw, ImageFont
import math, os

# ── Palette ────────────────────────────────────────────────────────────
BG_TOP    = (15,  14,  23)   # near-black navy
BG_BOT    = (22,  33,  62)   # deep blue
RED       = (230,  0,  18)   # Nintendo red
WHITE     = (255, 255, 255)
LGRAY     = (200, 210, 220)
DGRAY     = ( 80,  90, 110)
ACCENT    = ( 90, 160, 255)  # bright blue for arrow

FONT_PATH = "C:/Windows/Fonts/arialbd.ttf"
FONT_SLIM = "C:/Windows/Fonts/arial.ttf"

# ── Helpers ────────────────────────────────────────────────────────────
def vgradient(img: Image.Image, top_col, bot_col):
    """Fill img with a vertical gradient."""
    w, h = img.size
    draw = ImageDraw.Draw(img)
    for y in range(h):
        t = y / (h - 1)
        r = int(top_col[0] + (bot_col[0] - top_col[0]) * t)
        g = int(top_col[1] + (bot_col[1] - top_col[1]) * t)
        b = int(top_col[2] + (bot_col[2] - top_col[2]) * t)
        draw.line([(0, y), (w, y)], fill=(r, g, b))


def rounded_rect(draw: ImageDraw.ImageDraw, xy, radius, fill):
    x0, y0, x1, y1 = xy
    draw.rectangle([x0 + radius, y0, x1 - radius, y1], fill=fill)
    draw.rectangle([x0, y0 + radius, x1, y1 - radius], fill=fill)
    for cx, cy in [(x0+radius, y0+radius), (x1-radius, y0+radius),
                   (x0+radius, y1-radius), (x1-radius, y1-radius)]:
        draw.ellipse([cx-radius, cy-radius, cx+radius, cy+radius], fill=fill)


def draw_arrow(draw: ImageDraw.ImageDraw, cx, cy, size, color):
    """Draw a bold downward-pointing download arrow centred at (cx, cy)."""
    sw = int(size * 0.28)   # shaft width
    sh = int(size * 0.44)   # shaft height
    hw = int(size * 0.62)   # arrowhead width
    hh = int(size * 0.36)   # arrowhead height

    top = cy - size // 2
    # Shaft
    draw.rectangle([cx - sw//2, top,
                    cx + sw//2, top + sh], fill=color)
    # Arrowhead triangle
    draw.polygon([
        (cx,           top + sh + hh),
        (cx - hw//2,   top + sh),
        (cx + hw//2,   top + sh),
    ], fill=color)


def load_font(path, size):
    try:
        return ImageFont.truetype(path, size)
    except Exception:
        return ImageFont.load_default()


# ══════════════════════════════════════════════════════════════════════
# 1. ICON  (256 × 256)
# ══════════════════════════════════════════════════════════════════════
def make_icon(out_path: str):
    S = 256
    img = Image.new("RGB", (S, S))
    vgradient(img, BG_TOP, BG_BOT)
    draw = ImageDraw.Draw(img)

    # ── Red top bar ──
    draw.rectangle([0, 0, S, 18], fill=RED)

    # ── "NX" label in top-left ──
    f_nx = load_font(FONT_PATH, 20)
    draw.text((10, -1), "NX", font=f_nx, fill=WHITE)

    # ── Circle background for arrow ──
    cr = 72
    cx, cy = S // 2, S // 2 + 10
    draw.ellipse([cx-cr, cy-cr, cx+cr, cy+cr], fill=(30, 42, 74))
    draw.ellipse([cx-cr+3, cy-cr+3, cx+cr-3, cy+cr-3],
                 fill=None, outline=ACCENT, width=3)

    # ── Download arrow ──
    draw_arrow(draw, cx, cy, 88, ACCENT)

    # ── Small horizontal line under arrow tip (SD-card "floor") ──
    lw = 54
    floor_y = cy + 44 + 12
    draw.rectangle([cx - lw//2, floor_y, cx + lw//2, floor_y + 6],
                   fill=ACCENT)

    # ── App name at bottom ──
    f_title = load_font(FONT_PATH, 15)
    label = "Simple Downloader"
    bbox = draw.textbbox((0, 0), label, font=f_title)
    tw = bbox[2] - bbox[0]
    draw.text(((S - tw) // 2, S - 28), label, font=f_title, fill=LGRAY)

    img.save(out_path, "JPEG", quality=95)
    print(f"  icon  -> {out_path}  ({S}x{S})")


# ══════════════════════════════════════════════════════════════════════
# 2. SCREENSHOT / BANNER  (1280 × 720)  — HBStore listing image
# ══════════════════════════════════════════════════════════════════════
def make_screenshot(out_path: str):
    W, H = 1280, 720
    img = Image.new("RGB", (W, H))
    vgradient(img, BG_TOP, BG_BOT)
    draw = ImageDraw.Draw(img)

    # ── Top red stripe ──
    draw.rectangle([0, 0, W, 6], fill=RED)

    # ── Left panel: large icon / logo area ──
    panel_x, panel_y = 80, 90
    panel_w, panel_h = 380, 380
    rounded_rect(draw, [panel_x, panel_y,
                        panel_x + panel_w, panel_y + panel_h],
                 radius=24, fill=(22, 34, 64))

    # circle + arrow inside panel
    pcx = panel_x + panel_w // 2
    pcy = panel_y + panel_h // 2 - 10
    cr = 130
    draw.ellipse([pcx-cr, pcy-cr, pcx+cr, pcy+cr], fill=(14, 22, 46))
    draw.ellipse([pcx-cr+5, pcy-cr+5, pcx+cr-5, pcy+cr-5],
                 fill=None, outline=ACCENT, width=5)
    draw_arrow(draw, pcx, pcy, 160, ACCENT)
    lw = 96
    floor_y = pcy + 80 + 16
    draw.rectangle([pcx-lw//2, floor_y, pcx+lw//2, floor_y+10], fill=ACCENT)

    # ── Right panel: text content ──
    tx = panel_x + panel_w + 70
    ty = panel_y

    # App name
    f_big   = load_font(FONT_PATH, 64)
    f_med   = load_font(FONT_PATH, 32)
    f_small = load_font(FONT_SLIM, 26)
    f_tag   = load_font(FONT_SLIM, 22)

    draw.text((tx, ty), "NX Simple", font=f_big, fill=WHITE)
    draw.text((tx, ty + 72), "Downloader", font=f_big, fill=ACCENT)

    # Divider
    draw.rectangle([tx, ty + 152, tx + 460, ty + 155], fill=RED)

    # Description bullets
    bullets = [
        "Downloads files via HTTP / HTTPS",
        "Multiple download entries in one list",
        "Browse web server directory listings",
        "Configured with a simple .ini file",
        "SD card write enforcement",
        "Self-signed certificate support",
    ]
    by = ty + 172
    for b in bullets:
        draw.text((tx, by),      "•", font=f_small, fill=RED)
        draw.text((tx + 24, by), b,   font=f_small, fill=LGRAY)
        by += 38

    # Version / Author tags
    ty2 = max(panel_y + panel_h + 14, by + 10)
    for tag, col in [("v1.2.0", ACCENT), ("by Mayo0x0", LGRAY),
                     ("PolyForm Noncommercial", DGRAY)]:
        bbox = draw.textbbox((0,0), tag, font=f_tag)
        tw = bbox[2] - bbox[0] + 24
        rounded_rect(draw, [tx, ty2, tx + tw, ty2 + 34], radius=8,
                     fill=(30, 42, 74))
        draw.text((tx + 12, ty2 + 4), tag, font=f_tag, fill=col)
        tx += tw + 14

    # ── "Requires CFW" note at bottom right ──
    f_note = load_font(FONT_SLIM, 20)
    note = "Requires devkitPro to build  ·  Runs on Nintendo Switch (CFW)"
    bbox  = draw.textbbox((0,0), note, font=f_note)
    nw    = bbox[2] - bbox[0]
    draw.text((W - nw - 40, H - 36), note, font=f_note, fill=DGRAY)

    img.save(out_path, "JPEG", quality=92)
    print(f"  screenshot -> {out_path}  ({W}x{H})")


# ── entry point ────────────────────────────────────────────────────────
if __name__ == "__main__":
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    os.makedirs(os.path.join(root, "store"), exist_ok=True)

    print("Generating assets...")
    make_icon(os.path.join(root, "icon.jpg"))
    make_screenshot(os.path.join(root, "store", "screenshot.jpg"))
    print("Done.")
