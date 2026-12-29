"""TEMPEST JUKEBOX art for the launcher, from tools/jukebox/Jukebox.svg (Openclipart, public domain / CC0):
  art/panels/jukebox.png          the panel (1200x1600): the jukebox glowing on neon rays, under a TEMPEST JUKEBOX
                                  logo drawn in Tempest 2000's manner (no _logo.png: the launcher writes the title)
  art/panels/jukebox_machine.png  the jukebox alone (the jukebox page draws it on the left)
Needs rsvg-convert (macOS: brew install librsvg) on the PATH, Pillow and numpy.
Run: python3 -I tools/jukebox_art.py"""
import math
import os
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
svg = os.path.join(root, 'tools', 'jukebox', 'Jukebox.svg')
panels = os.path.join(root, 'art', 'panels')

FONTS = [r'C:\Windows\Fonts\ariblk.ttf', '/System/Library/Fonts/Supplemental/Arial Black.ttf',
         '/usr/share/fonts/truetype/msttcorefonts/Arial_Black.ttf']


def render_svg(height):
    out = os.path.join(tempfile.mkdtemp(), 'jukebox.png')
    subprocess.run(['rsvg-convert', '-h', str(height), svg, '-o', out], check=True)
    return Image.open(out).convert('RGBA')


def gradient_map(t, stops):
    t = np.clip(t, 0, 1)
    out = np.zeros(t.shape + (3,), np.float32)
    for (a, ca), (b, cb) in zip(stops, stops[1:]):
        m = (t >= a) & (t <= b)
        f = ((t - a) / max(b - a, 1e-6))[..., None]
        out[m] = (np.array(ca) * (1 - f) + np.array(cb) * f)[m]
    return out


def chamfer(x0, y0, x1, y1, c, corners='abcd'):
    """A rectangle's outline with its corners cut by c (a = top left, b = top right, c = bottom right, d = bottom left)."""
    pts = []
    pts += [(x0, y0 + c), (x0 + c, y0)] if 'a' in corners else [(x0, y0)]
    pts += [(x1 - c, y0), (x1, y0 + c)] if 'b' in corners else [(x1, y0)]
    pts += [(x1, y1 - c), (x1 - c, y1)] if 'c' in corners else [(x1, y1)]
    pts += [(x0 + c, y1), (x0, y1 - c)] if 'd' in corners else [(x0, y1)]
    return pts


def block_letter(ch, w, h, t, c):
    """One of JUKEBOX's letters in Tempest 2000's "2000" manner: thick strokes, corners cut. A mask of w x h.
    t = stroke, c = the corner cut."""
    m = Image.new('L', (w, h), 0)
    d = ImageDraw.Draw(m)
    on, off = 255, 0
    mid = h // 2
    if ch == 'O':
        d.polygon(chamfer(0, 0, w, h, c), fill=on)
        d.polygon(chamfer(t, t, w - t, h - t, c * 0.5), fill=off)
    elif ch == 'U':
        d.polygon(chamfer(0, 0, w, h, c, 'cd'), fill=on)
        d.polygon(chamfer(t, -1, w - t, h - t, c * 0.5, 'cd'), fill=off)
    elif ch == 'J':
        d.polygon(chamfer(0, int(h * 0.5), w, h, c, 'cd'), fill=on)
        d.rectangle((w - t, 0, w, h - c), fill=on)
        d.polygon(chamfer(t, int(h * 0.5) - 1, w - t, h - t, c * 0.5, 'cd'), fill=off)
        d.rectangle((w - t, 0, w, h - c), fill=on)
    elif ch == 'E':
        d.polygon(chamfer(0, 0, w, h, c, 'ad'), fill=on)
        d.rectangle((t, t, w, mid - t // 2), fill=off)
        d.rectangle((t, mid + t // 2, w, h - t), fill=off)
        d.rectangle((t, mid - t // 2, int(w * 0.8), mid + t // 2), fill=on)
    elif ch == 'B':
        d.polygon(chamfer(0, 0, w, h, c, 'bc'), fill=on)   # (square on the left: not an O)
        d.polygon([(w, mid - c * 0.6), (w - c * 0.6, mid), (w, mid + c * 0.6)], fill=off)   # the waist
        d.polygon(chamfer(t, t, w - t, mid - t // 2, c * 0.5, 'bc'), fill=off)
        d.polygon(chamfer(t, mid + t // 2, w - t, h - t, c * 0.5, 'bc'), fill=off)
    elif ch == 'K':
        d.rectangle((0, 0, t, h), fill=on)
        k = t * 1.15
        d.polygon([(t, mid - k / 2), (w - k, 0), (w, 0), (w, k * 0.3), (t + k * 0.9, mid), (t, mid + k / 2)], fill=on)
        d.polygon([(t, mid - k / 2), (t + k * 0.9, mid), (w, h - k * 0.3), (w, h), (w - k, h), (t, mid + k / 2)], fill=on)
    elif ch == 'X':
        k = t * 1.15
        d.polygon([(0, 0), (k, 0), (w, h), (w - k, h)], fill=on)
        d.polygon([(w - k, 0), (w, 0), (k, h), (0, h)], fill=on)
    return m


def dilate(mask, r):
    """The mask grown by about r pixels (a few small max filters: one big one is slow)."""
    while r > 0:
        k = min(r, 6)
        mask = mask.filter(ImageFilter.MaxFilter(2 * k + 1))
        r -= k
    return mask


def logo():
    """In Tempest 2000's manner: "JUKEBOX" big at the back in chamfered block letters, black with a red outline (as its
    "2000"); "TEMPEST" across the middle, wide and leaning, a red face over a yellow - orange depth, rimmed in yellow
    inside a thin red edge."""
    path = next((p for p in FONTS if os.path.exists(p)), None)
    if not path:
        sys.exit('no Arial Black font found')
    # the back word
    lw, lh, gap, pad = 250, 450, 14, 40
    word = 'JUKEBOX'
    bw = len(word) * lw + (len(word) - 1) * gap + 2 * pad
    bmask = Image.new('L', (bw, lh + 2 * pad), 0)
    for i, ch in enumerate(word):
        bmask.paste(255, (pad + i * (lw + gap), pad), block_letter(ch, lw, lh, 74, 80))
    edge = dilate(bmask, 6)
    back = Image.new('RGBA', bmask.size, (0, 0, 0, 0))
    back.paste((215, 20, 10, 255), (0, 0), edge)
    back.paste((6, 3, 8, 255), (0, 0), bmask)
    # the front word: wide, leaning; its depth goes back to the left, yellow far, orange near, the red face on top
    f = ImageFont.truetype(path, 160)
    bb = ImageDraw.Draw(Image.new('L', (1, 1))).textbbox((0, 0), 'TEMPEST', font=f)
    tw, th = bb[2] - bb[0], bb[3] - bb[1]
    face = Image.new('L', (tw + 40, th + 40), 0)
    ImageDraw.Draw(face).text((20 - bb[0], 20 - bb[1]), 'TEMPEST', font=f, fill=255)
    face = face.resize((int(face.width * 1.35), face.height), Image.LANCZOS)   # wide
    face = skew(face, 0.28)
    depth, P = 42, 40
    W, H = face.width + depth + 2 * P, face.height + depth + 2 * P
    fx, fy = P + depth, P   # the face; the depth steps go left and down from it
    solid = Image.new('L', (W, H), 0)
    for k in range(depth + 1):
        solid.paste(255, (fx - k, fy + k // 4), face)
    rim = dilate(solid, 11)
    outer = dilate(rim, 4)
    front = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    front.paste((200, 20, 10, 255), (0, 0), outer)
    front.paste((255, 235, 30, 255), (0, 0), rim)
    for k in range(depth, 0, -1):
        f_ = k / depth   # 1 far .. 0 near
        col = tuple(int(a * f_ + b * (1 - f_)) for a, b in zip((255, 225, 40), (245, 95, 10))) + (255,)
        front.paste(col, (fx - k, fy + k // 4), face)
    front.paste((228, 32, 22, 255), (fx, fy), face)
    out_w = max(back.width, front.width)
    out = Image.new('RGBA', (out_w, back.height), (0, 0, 0, 0))
    out.alpha_composite(back, ((out_w - back.width) // 2, 0))
    out.alpha_composite(front, ((out_w - front.width) // 2, (back.height - front.height) // 2 + 6))
    bbox = out.getchannel('A').getbbox()
    return out.crop(bbox)


def skew(im, k):
    """Leaned forward by k (x moves k pixels a pixel up)."""
    w, h = im.size
    return im.transform((w + int(k * h), h), Image.AFFINE, (1, -k, k * h, 0, 1, 0), Image.BICUBIC)


def panel(machine):
    W, H = 1200, 1600
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    # deep purple, lighter low in the middle, with rays of neon fanning up from behind the jukebox
    cx, cy = W / 2, H * 0.62
    d = np.hypot((xx - cx) / W, (yy - cy) / H)
    bg = np.stack([18 + 40 * np.exp(-d * 4), 6 + 10 * np.exp(-d * 4), 34 + 60 * np.exp(-d * 4)], -1)
    ang = np.arctan2(yy - cy, xx - cx)
    rays = (0.5 + 0.5 * np.cos(ang * 18)) ** 6 * np.clip(1.4 - d * 1.6, 0, 1)
    hue = (ang / (2 * math.pi) + 0.5) * 6
    ray_col = gradient_map((hue % 1.0), [(0, (255, 60, 200)), (0.33, (255, 150, 40)), (0.66, (0, 220, 255)),
                                         (1, (255, 60, 200))])
    img = bg + ray_col * rays[..., None] * 0.55
    out = Image.fromarray(np.clip(img, 0, 255).astype(np.uint8), 'RGB').convert('RGBA')
    m = machine.resize((int(machine.width * 1120 / machine.height), 1120), Image.LANCZOS)
    mx, my = (W - m.width) // 2, H - m.height - 50
    glow = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    glow.alpha_composite(m, (mx, my))
    glow = glow.filter(ImageFilter.GaussianBlur(40))
    out.alpha_composite(glow)
    out.alpha_composite(glow)
    out.alpha_composite(m, (mx, my))
    lg = logo()
    lg = lg.resize((1060, int(lg.height * 1060 / lg.width)), Image.LANCZOS)
    shade = Image.new('RGBA', out.size, (0, 0, 0, 0))   # a soft dark pool under it, so it reads over the rays
    shade.paste((0, 0, 0, 170), ((W - lg.width) // 2, 40), lg.getchannel('A'))
    out.alpha_composite(shade.filter(ImageFilter.GaussianBlur(24)))
    out.alpha_composite(lg, ((W - lg.width) // 2, max(30, (my - lg.height) // 2)))
    return out.convert('RGB')


def main():
    machine = render_svg(1600)
    trimmed = machine.crop(machine.getchannel('A').getbbox())
    trimmed.resize((int(trimmed.width * 1000 / trimmed.height), 1000), Image.LANCZOS).save(
        os.path.join(panels, 'jukebox_machine.png'), optimize=True)
    panel(trimmed).save(os.path.join(panels, 'jukebox.png'), optimize=True)
    print('wrote jukebox.png, jukebox_machine.png in', panels)


if __name__ == '__main__':
    main()
