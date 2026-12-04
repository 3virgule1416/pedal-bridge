#!/usr/bin/env python3
"""Maquettes de l'écran OLED, affichées sur le vrai écran.

    python3 oled_maquettes.py            # les 4 écrans, 5 s chacun, 2 tours
    python3 oled_maquettes.py loop       # un seul : pedal, drum, loop, saves

Polices : Terminus (console, /usr/share/consolefonts, licence OFL).
"""
import gzip
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from oled_test import Oled, W, H  # noqa: E402

FONTS = "/usr/share/consolefonts"


class Psf:
    def __init__(self, name):
        d = gzip.open(os.path.join(FONTS, name)).read()
        self.map = {}
        if d[:4] == b"\x72\xb5\x4a\x86":
            _, hs, flags, n, cs, self.h, self.w = struct.unpack("<7I", d[4:32])
            glyphs = d[hs:hs + n * cs]
            tab = d[hs + n * cs:]
            if flags & 1:
                g = 0
                for entry in tab.split(b"\xff")[:n]:
                    first = entry.split(b"\xfe")[0]
                    for ch in first.decode("utf-8", "ignore"):
                        self.map.setdefault(ch, g)
                    g += 1
        else:
            mode, cs = d[2], d[3]
            n = 512 if mode & 1 else 256
            self.h, self.w = cs, 8
            glyphs = d[4:4 + n * cs]
            if mode & 2:
                tab = d[4 + n * cs:]
                g, i = 0, 0
                seq = False
                while g < n and i + 1 < len(tab):
                    u = tab[i] | tab[i + 1] << 8
                    i += 2
                    if u == 0xFFFF:
                        g += 1
                        seq = False
                    elif u == 0xFFFE:
                        seq = True
                    elif not seq:
                        self.map.setdefault(chr(u), g)
            cs = self.h
        self.cs = len(glyphs) // n
        self.glyphs = glyphs
        self.rb = (self.w + 7) // 8
        if not self.map:
            self.map = {chr(i): i for i in range(n)}

    def has(self, ch):
        return ch in self.map

    def width(self, s):
        return len(s) * self.w


class Fb:
    def __init__(self):
        self.b = [0] * (W * H // 8)

    def px(self, x, y, on=True):
        if 0 <= x < W and 0 <= y < H:
            i, m = (y // 8) * W + x, 1 << (y % 8)
            self.b[i] = self.b[i] | m if on else self.b[i] & ~m

    def rect(self, x, y, w, h, fill=False, on=True):
        for yy in range(y, y + h):
            for xx in range(x, x + w):
                if fill or yy in (y, y + h - 1) or xx in (x, x + w - 1):
                    self.px(xx, yy, on)

    def hline(self, y):
        self.rect(0, y, W, 1, True)

    def text(self, f, x, y, s, on=True, align="l", clip=(0, W)):
        if align == "r":
            x -= f.width(s)
        elif align == "c":
            x -= f.width(s) // 2
        for ch in s:
            if x + f.w <= clip[0] or x >= clip[1]:
                x += f.w
                continue
            g = f.map.get(ch, f.map.get("?", 0))
            base = g * f.cs
            for r in range(f.h):
                row = int.from_bytes(f.glyphs[base + r * f.rb:base + (r + 1) * f.rb], "big")
                for c in range(f.w):
                    if row >> (f.rb * 8 - 1 - c) & 1 and clip[0] <= x + c < clip[1]:
                        self.px(x + c, y + r, on)
            x += f.w


S = Psf("Lat15-Terminus12x6.psf.gz")        # 6 x 12 : 21 lettres
B = Psf("Lat15-TerminusBold20x10.psf.gz")   # 10 x 20 : 12 lettres
DOT = "·" if S.has("·") else "-"


def pedal():
    f = Fb()
    f.text(S, 0, 0, "PEDAL")
    f.text(S, W, 0, "Snap 2", align="r")
    f.hline(13)
    f.text(B, W // 2, 22, "Clean Amb", align="c")
    f.text(S, W // 2, 52, "preset 4 / 12", align="c")
    return f


def drum():
    f = Fb()
    f.text(S, 0, 0, "Rock > Straight")
    f.text(S, 0, 12, "Beat 3 %s GMRockKit" % DOT)
    f.hline(25)
    f.text(B, 0, 28, "CHORUS")
    f.text(B, W, 28, "B", align="r")
    f.text(S, 0, 52, "120 BPM 4/4")
    for i in range(4):                       # temps : 1 plein, les autres vides
        f.rect(84 + i * 11, 53, 9, 10, fill=(i == 0))
    return f


def loop():
    f = Fb()
    f.text(S, 0, 0, "VERSE")
    f.text(S, W, 0, "mes. 3/4", align="r")
    f.hline(13)
    cells = [("1", "joue", True), ("2", "REC", False), ("3", "8m", False), ("4", "-", False)]
    for i, (n, st, sel) in enumerate(cells):
        x = i * 32
        f.rect(x, 15, 31, 27, fill=sel)
        f.text(S, x + 16, 16, n, on=not sel, align="c")
        f.text(S, x + 16, 28, st, on=not sel, align="c")
    f.rect(0, 44, W, 6)
    f.rect(0, 44, 80, 6, fill=True)
    f.text(S, 0, 52, "120 BPM")
    f.text(S, W, 52, "dub au 1", align="r")
    return f


def saves():
    f = Fb()
    f.text(S, 0, 0, "SAVES")
    f.text(S, W, 0, "2 / 5", align="r")
    f.hline(13)
    f.text(B, 0, 17, "Rock 2")
    f.text(S, 0, 39, "Rock/Straight/Beat 3")
    f.text(S, 0, 52, "chargé %s modifié" % DOT)
    return f


M = Psf("Lat15-TerminusBold16.psf.gz")      # 8 x 16 : 16 lettres


def scroll_pos(t, over, pause=2.0, speed=20.0):
    """Décalage (points) d'un texte trop long de `over` points : début 2 s,
    glisse, fin 2 s, retour."""
    run = over / speed
    t %= 2 * (pause + run)
    if t < pause:
        return 0
    if t < pause + run:
        return int((t - pause) * speed)
    if t < 2 * pause + run:
        return over
    return over - int((t - 2 * pause - run) * speed)


def defile(t):
    f = Fb()
    style = "Latin > Cha-cha and Afro"
    beat = "Dreaming In Theaters very fast (grooves)"
    for y, s in ((0, style), (12, beat)):
        over = max(0, S.width(s) - W)
        f.text(S, -scroll_pos(t, over), y, s)
    f.hline(25)
    name = "PRE-CHORUS"                     # 10 lettres : en gros
    f.text(B, 0, 28, name)
    f.text(B, W, 28, "B", align="r")
    f.text(S, 0, 52, "120 BPM 4/4")
    return f


def defile_saves(t):
    f = Fb()
    f.text(S, 0, 0, "SAVES")
    f.text(S, W, 0, "2 / 5", align="r")
    f.hline(13)
    name = "Répétition samedi"              # 17 lettres : moyen, puis défile
    over = max(0, M.width(name) - W)
    f.text(M, -scroll_pos(t, over), 19, name)
    f.text(S, 0, 39, "Rock/Straight/Beat 3")
    f.text(S, 0, 52, "chargé %s modifié" % DOT)
    return f


PAGES = {"pedal": pedal, "drum": drum, "loop": loop, "saves": saves}


def main():
    o = Oled()
    o.init()
    if len(sys.argv) > 1 and sys.argv[1] == "defile":
        t0 = time.monotonic()
        while time.monotonic() - t0 < 60:
            t = time.monotonic() - t0
            o.show((defile if t < 35 else defile_saves)(t).b)
            time.sleep(0.04)
        return 0
    if len(sys.argv) > 1:
        o.show(PAGES[sys.argv[1]]().b)
        return 0
    for _ in range(2):
        for name, fn in PAGES.items():
            print(name, flush=True)
            o.show(fn().b)
            time.sleep(5)
    return 0


if __name__ == "__main__":
    sys.exit(main())
