#!/usr/bin/env python3
"""16x16 colour pixel-art menu icons -> RGB565 C arrays.

  tools/gen-icons.py > firmware/main/icons.c        (--preview: PNG)
"""
import math, sys
from PIL import Image, ImageDraw

KEY = (255, 0, 255)          # transparent
N = 16

def new():
    img = Image.new("RGB", (N, N), KEY)
    return img, ImageDraw.Draw(img)

def rr(d, box, fill):        # tiny rounded rect: cut the corners
    x0, y0, x1, y1 = box
    d.rectangle(box, fill=fill)
    for (x, y) in [(x0, y0), (x1, y0), (x0, y1), (x1, y1)]:
        d.point((x, y), fill=KEY)

def apps():
    img, d = new()
    rr(d, (1, 1, 6, 6), (255, 138, 40))
    rr(d, (9, 1, 14, 6), (255, 210, 60))
    rr(d, (1, 9, 6, 14), (90, 210, 100))
    rr(d, (9, 9, 14, 14), (70, 150, 255))
    for (x, y) in [(2, 2), (10, 2), (2, 10), (10, 10)]:      # highlight
        d.point((x, y), fill=(255, 255, 255))
    return img

def webui():
    img, d = new()
    frame = (80, 150, 255)
    rr(d, (0, 1, 15, 14), frame)
    d.rectangle((1, 4, 14, 13), fill=(20, 28, 48))
    d.point((2, 2), fill=(255, 95, 86)); d.point((4, 2), fill=(255, 189, 46)); d.point((6, 2), fill=(39, 201, 63))
    c = (120, 230, 255)
    # < / >
    for (x, y) in [(5, 6), (4, 7), (3, 8), (4, 9), (5, 10)]: d.point((x, y), fill=c)
    for (x, y) in [(10, 6), (11, 7), (12, 8), (11, 9), (10, 10)]: d.point((x, y), fill=c)
    for (x, y) in [(8, 6), (8, 7), (7, 8), (7, 9), (7, 10)]: d.point((x, y), fill=(255, 255, 255))
    return img

def wifi():
    img, d = new()
    col = [(60, 200, 255), (90, 215, 255), (140, 230, 255)]
    for i, r in enumerate([13, 9, 5]):
        cx, cy = 7.5, 13.5
        for a in range(225, 316, 2):
            for rr_ in (r - 0.5, r):
                x = cx + rr_ * math.cos(math.radians(a)); y = cy + rr_ * math.sin(math.radians(a))
                d.point((round(x), round(y)), fill=col[i])
    d.rectangle((7, 12, 8, 13), fill=(255, 255, 255))
    return img

def settings():
    img, d = new()
    g = (170, 178, 196)
    cx = cy = 7.5
    for k in range(8):
        a = math.radians(k * 45)
        for t in (-1, 0, 1):
            for r in (6.0, 7.0):
                x = cx + r * math.cos(a) - t * 0.9 * math.sin(a)
                y = cy + r * math.sin(a) + t * 0.9 * math.cos(a)
                d.point((round(x), round(y)), fill=g)
    d.ellipse((2, 2, 13, 13), fill=g)
    d.ellipse((5, 5, 10, 10), fill=(40, 44, 56))
    d.point((4, 4), fill=(230, 235, 245)); d.point((5, 3), fill=(230, 235, 245))
    return img

def about():
    img, d = new()
    d.ellipse((0, 0, 15, 15), fill=(170, 110, 255))
    w = (255, 255, 255)
    d.rectangle((7, 3, 8, 4), fill=w)
    d.rectangle((7, 6, 8, 12), fill=w)
    d.point((6, 6), fill=w); d.point((6, 12), fill=w); d.point((9, 12), fill=w)
    d.point((4, 3), fill=(215, 185, 255))
    return img

def hotspot():
    img, d = new()
    c = (255, 180, 60); c2 = (255, 210, 120)
    d.rectangle((7, 7, 8, 14), fill=c)              # mast
    d.rectangle((5, 14, 10, 15), fill=c)            # base
    d.rectangle((6, 4, 9, 6), fill=(255, 235, 190)) # antenna head
    for r, col in ((4.5, c2), (7.5, c)):            # waves left / right
        for a in range(-50, 51, 3):
            x = r * math.cos(math.radians(a)); y = r * math.sin(math.radians(a))
            d.point((round(8.5 + x), round(5 + y)), fill=col)
            d.point((round(6.5 - x), round(5 + y)), fill=col)
    return img

def usb():
    img, d = new()
    c = (120, 200, 255); w = (225, 240, 255)
    d.rectangle((7, 2, 8, 12), fill=c)              # trunk
    d.polygon([(7, 0), (8, 0), (10, 3), (5, 3)], fill=w)   # arrow head
    d.rectangle((3, 6, 4, 8), fill=c); d.rectangle((3, 9, 7, 9), fill=c)      # left branch + round end
    d.rectangle((2, 5, 5, 6), fill=c)
    d.rectangle((11, 4, 12, 7), fill=c); d.rectangle((8, 8, 12, 8), fill=c)    # right branch + square end
    d.rectangle((10, 3, 13, 4), fill=c)
    d.ellipse((5, 12, 10, 15), fill=c)              # base dot
    return img

def files():
    img, d = new()
    back = (230, 170, 50); front = (255, 205, 80)
    rr(d, (0, 2, 6, 5), back)                       # tab
    rr(d, (0, 4, 15, 14), back)
    rr(d, (1, 6, 15, 14), front)
    d.line((2, 7, 14, 7), fill=(255, 230, 150))
    return img

def tools():
    img, d = new()
    m = (180, 188, 205); h = (235, 240, 250); r = (255, 110, 90)
    d.line((3, 12, 11, 4), fill=m, width=2)          # wrench shaft
    d.ellipse((9, 0, 15, 6), fill=m); d.rectangle((12, 0, 13, 3), fill=KEY)   # open end
    d.point((10, 2), fill=h)
    d.rectangle((1, 12, 5, 15), fill=r); d.point((2, 13), fill=(255, 170, 150))  # handle grip
    return img

def bt():
    img, d = new()
    rr(d, (3, 0, 12, 15), (40, 110, 230))
    w = (255, 255, 255)
    d.line((7, 2, 7, 13), fill=w)                     # spine
    d.line((7, 2, 10, 5), fill=w); d.line((10, 5, 5, 10), fill=w)
    d.line((7, 13, 10, 10), fill=w); d.line((10, 10, 5, 5), fill=w)
    return img

def ports():
    img, d = new()
    body = (60, 170, 110); pin = (235, 200, 90)
    rr(d, (1, 4, 14, 12), body)                       # header block
    for x in (3, 7, 11):
        d.rectangle((x, 0, x + 1, 4), fill=pin)       # pins up
        d.rectangle((x, 12, x + 1, 15), fill=pin)     # pins down
        d.rectangle((x, 7, x + 1, 9), fill=(20, 60, 40))
    return img

def audio():
    img, d = new()
    c = (230, 120, 220); w = (255, 210, 250)
    d.rectangle((1, 5, 4, 10), fill=c)                # box
    d.polygon([(4, 5), (9, 1), (9, 14), (4, 10)], fill=c)   # cone
    for r, col in ((3.5, w), (6.0, c)):
        for a in range(-45, 46, 6):
            x = 9 + r * math.cos(math.radians(a)); y = 7.5 + r * math.sin(math.radians(a))
            d.point((round(x), round(y)), fill=col)
    return img

def sensors():
    img, d = new()
    ring = (90, 200, 220); dot = (255, 140, 60)
    d.ellipse((1, 1, 14, 14), outline=ring)
    d.ellipse((4, 4, 11, 11), outline=(60, 140, 160))
    d.line((7, 0, 8, 15), fill=(60, 140, 160)); d.line((0, 7, 15, 8), fill=(60, 140, 160))
    d.rectangle((9, 4, 11, 6), fill=dot)              # the "ball"
    return img

def device():
    img, d = new()
    body = (150, 160, 180); key = (230, 234, 242)
    rr(d, (0, 3, 15, 13), body)
    for y in (5, 8):
        for x in range(2, 14, 3):
            d.rectangle((x, y, x + 1, y + 1), fill=key)
    d.rectangle((4, 11, 11, 11), fill=key)            # space bar
    return img

def keyboard():
    """keyboard mode: a keyboard with its cable going up to a computer"""
    img, d = new()
    body = (90, 200, 160); key = (235, 250, 244); cable = (200, 210, 225)
    rr(d, (0, 7, 15, 15), body)
    for y in (9, 11):
        for x in range(2, 14, 3):
            d.rectangle((x, y, x + 1, y), fill=key)
    d.rectangle((4, 13, 11, 13), fill=key)            # space bar
    d.line((8, 6, 8, 4), fill=cable); d.line((8, 4, 11, 4), fill=cable); d.line((11, 4, 11, 2), fill=cable)
    d.rectangle((10, 0, 12, 1), fill=(255, 255, 255))  # plug
    return img

def remote():
    """remote: a remote control with a power button, sending IR"""
    img, d = new()
    body = (80, 88, 110); btn = (210, 216, 230)
    rr(d, (4, 6, 11, 15), body)
    d.rectangle((6, 8, 9, 9), fill=(255, 80, 80))     # power
    for y in (11, 13):
        for x in (6, 9):
            d.point((x, y), fill=btn)
    d.rectangle((7, 5, 8, 5), fill=(255, 130, 130))  # IR LED
    for r_, c in ((2.5, (255, 120, 170)), (4.5, (255, 180, 210))):
        for a in range(205, 336, 5):
            x = 7.5 + r_ * math.cos(math.radians(a)); y = 4.5 + r_ * math.sin(math.radians(a))
            d.point((round(x), round(y)), fill=c)
    return img

def calc():
    """calculator: a body with a display and keys"""
    img, d = new()
    rr(d, (2, 0, 13, 15), (70, 76, 96))
    d.rectangle((4, 2, 11, 5), fill=(150, 230, 170))
    for y in (7, 10, 13):
        for x in (4, 7, 10):
            d.rectangle((x, y, x + 1, y + 1), fill=(255, 150, 60) if (x, y) == (10, 13) else (220, 224, 232))
    return img

def c_prog():
    """programmer: 0 1 bits"""
    img, d = new()
    on = (120, 200, 255); off = (60, 70, 96)
    for row, bits in enumerate(("1011", "0110", "1101", "0011")):
        for i, b in enumerate(bits):
            d.rectangle((1 + i * 4, 1 + row * 4, 2 + i * 4, 2 + row * 4), fill=on if b == "1" else off)
    return img

def c_elec():
    """electronics: a resistor on a wire"""
    img, d = new()
    wire = (200, 206, 220)
    d.line((0, 8, 3, 8), fill=wire); d.line((12, 8, 15, 8), fill=wire)
    rr(d, (3, 5, 12, 11), (220, 190, 140))
    for x, c in ((5, (140, 80, 30)), (7, (20, 20, 20)), (9, (230, 40, 40)), (11, (212, 175, 55))):
        d.line((x, 5, x, 11), fill=c)
    return img

def c_units():
    """units: a ruler"""
    img, d = new()
    d.polygon([(0, 11), (11, 0), (15, 4), (4, 15)], fill=(250, 210, 90))
    for i in range(1, 6):
        x, y = 1 + i * 2, 10 - i * 2
        d.line((x, y, x + (2 if i % 2 else 1), y + (2 if i % 2 else 1)), fill=(120, 90, 30))
    return img

def c_life():
    """everyday: a receipt with a percent sign"""
    img, d = new()
    d.rectangle((3, 0, 12, 15), fill=(235, 238, 245))
    for x in range(3, 13, 2):
        d.point((x, 15), fill=(0, 0, 0, 0))
    ink = (230, 90, 90)
    d.rectangle((5, 3, 6, 4), fill=ink); d.rectangle((9, 9, 10, 10), fill=ink)
    d.line((10, 3, 5, 10), fill=ink)
    d.line((5, 12, 10, 12), fill=(150, 156, 170))
    return img

def c_graph():
    """graph: a curve on axes"""
    img, d = new()
    axis = (150, 156, 170)
    d.line((1, 8, 15, 8), fill=axis); d.line((3, 1, 3, 15), fill=axis)
    pts = [(x, 8 - round(5 * math.sin((x - 1) / 14 * 2 * math.pi))) for x in range(1, 16)]
    d.line(pts, fill=(255, 150, 60))
    return img

def python():
    """python: a terminal window with a >>> prompt and a cursor"""
    img, d = new()
    rr(d, (0, 1, 15, 14), (60, 68, 92))
    d.rectangle((1, 2, 14, 3), fill=(255, 200, 70))           # title bar
    d.rectangle((1, 4, 14, 13), fill=(22, 26, 38))
    for x0 in (2, 5, 8):                                      # >>>
        d.point((x0, 6), fill=(255, 200, 70)); d.point((x0 + 1, 7), fill=(255, 200, 70)); d.point((x0, 8), fill=(255, 200, 70))
    d.rectangle((11, 7, 12, 8), fill=(110, 220, 130))         # cursor
    d.line((2, 11, 9, 11), fill=(120, 200, 255))              # output line
    return img

def clock():
    """clock: a round face with two hands"""
    img, d = new()
    d.ellipse((0, 0, 15, 15), fill=(90, 170, 255))
    d.ellipse((2, 2, 13, 13), fill=(240, 246, 255))
    for (x, y) in [(7, 3), (12, 7), (7, 12), (3, 7)]:
        d.point((x, y), fill=(120, 130, 150))
    d.line((7, 7, 7, 4), fill=(40, 48, 70))           # hour hand
    d.line((7, 7, 10, 9), fill=(255, 120, 40))         # minute hand
    d.point((7, 7), fill=(40, 48, 70))
    return img

def logger():
    """logger: a chart with a rising line and a record dot"""
    img, d = new()
    rr(d, (0, 1, 15, 14), (36, 42, 60))
    d.line((2, 3, 2, 12), fill=(150, 158, 180)); d.line((2, 12, 13, 12), fill=(150, 158, 180))   # axes
    d.line([(3, 10), (6, 7), (8, 9), (12, 4)], fill=(110, 220, 130))
    d.rectangle((11, 2, 13, 4), fill=(255, 90, 80))
    return img

def synth():
    """synth: piano keys under a wave"""
    img, d = new()
    rr(d, (0, 6, 15, 15), (235, 238, 245))
    for x in (2, 5, 9, 12):
        d.rectangle((x, 6, x + 1, 11), fill=(30, 32, 44))       # black keys
    for x in (3, 7, 11):
        d.line((x + 1, 12, x + 1, 15), fill=(150, 156, 172))    # gaps between white keys
    pts = [(x, 3 - round(2.4 * math.sin(x / 15 * 2 * math.pi * 1.5))) for x in range(16)]
    d.line(pts, fill=(255, 140, 50))
    return img

def messenger():
    """messenger: two speech bubbles"""
    img, d = new()
    rr(d, (0, 1, 10, 8), (90, 170, 255))
    d.polygon([(2, 8), (2, 11), (5, 8)], fill=(90, 170, 255))
    rr(d, (5, 6, 15, 13), (110, 220, 130))
    d.polygon([(13, 13), (13, 15), (10, 13)], fill=(110, 220, 130))
    for x in (8, 10, 12):
        d.point((x, 9), fill=(255, 255, 255))
    return img

def music():
    """music: two beamed eighth notes"""
    img, d = new()
    c = (255, 120, 180)
    d.polygon([(5, 2), (14, 0), (14, 3), (5, 5)], fill=c)        # beam
    d.rectangle((5, 3, 6, 12), fill=c)                            # stems
    d.rectangle((13, 1, 14, 10), fill=c)
    d.ellipse((1, 10, 6, 14), fill=c)                             # heads
    d.ellipse((9, 8, 14, 12), fill=c)
    d.point((3, 11), fill=(255, 220, 235)); d.point((11, 9), fill=(255, 220, 235))
    return img

def lab():
    """lab: a flask with liquid and a bubble"""
    img, d = new()
    glass = (200, 210, 225)
    d.rectangle((6, 0, 9, 5), outline=glass)
    d.polygon([(6, 5), (9, 5), (14, 14), (1, 14)], outline=glass)
    d.polygon([(4, 9), (11, 9), (13, 13), (2, 13)], fill=(80, 200, 140))
    d.point((7, 11), fill=(220, 255, 230)); d.point((9, 12), fill=(220, 255, 230))
    d.line((5, 0, 10, 0), fill=(255, 255, 255))
    return img

ICONS = [("apps", apps), ("webui", webui), ("wifi", wifi), ("settings", settings), ("about", about),
         ("hotspot", hotspot), ("usb", usb), ("files", files), ("tools", tools),
         ("bt", bt), ("ports", ports), ("audio", audio), ("sensors", sensors), ("device", device),
         ("keyboard", keyboard), ("remote", remote), ("calc", calc), ("c_prog", c_prog),
         ("c_elec", c_elec), ("c_units", c_units), ("c_life", c_life), ("c_graph", c_graph), ("lab", lab), ("python", python), ("clock", clock), ("logger", logger), ("synth", synth), ("messenger", messenger), ("music", music)]

def rgb565(c):
    r, g, b = c
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)

if __name__ == "__main__":
    imgs = [(n, f()) for n, f in ICONS]
    if len(sys.argv) > 1 and sys.argv[1] == "--preview":
        sheet = Image.new("RGB", (len(imgs) * 64 + 16, 80), (18, 18, 22))
        for i, (n, im) in enumerate(imgs):
            px = im.load()
            for y in range(N):
                for x in range(N):
                    if px[x, y] == KEY: px[x, y] = (18, 18, 22)
            sheet.paste(im.resize((48, 48), Image.NEAREST), (16 + i * 64, 16))
        sheet.resize((sheet.width * 2, sheet.height * 2), Image.NEAREST).save("/tmp/icons.png")
        print("/tmp/icons.png")
        sys.exit()
    out = ["/* Generated by tools/gen-icons.py - do not edit. RGB565, 0xF81F = transparent. */",
           "#include <stdint.h>", '#include "icons.h"', ""]
    for n, im in imgs:
        px = im.load()
        vals = [0xF81F if px[x, y] == KEY else rgb565(px[x, y]) for y in range(N) for x in range(N)]
        out.append(f"const uint16_t icon_{n}[256] = {{")
        for y in range(N):
            out.append("    " + ",".join(f"0x{v:04x}" for v in vals[y * N:(y + 1) * N]) + ",")
        out.append("};")
    print("\n".join(out))
