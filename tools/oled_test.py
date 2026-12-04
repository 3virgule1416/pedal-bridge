#!/usr/bin/env python3
"""Test de l'écran OLED (Waveshare 2.42", SSD1309, 128x64, SPI).

    python3 oled_test.py          # cadre, croix et « DLS OK »
    python3 oled_test.py off      # éteint l'écran

Branchement : DIN 19, CLK 23, CS 24 (spidev0.0), DC 22 (GPIO25),
RST 13 (GPIO27), VCC 1 (3,3 V), GND 6. Il faut dtparam=spi=on.
"""
import sys
import time

import gpiod
import spidev

W, H = 128, 64
DC, RST = 25, 27

# Police 5x7 : une colonne par octet, bit 0 en haut.
FONT = {
    "D": [0x7F, 0x41, 0x41, 0x22, 0x1C],
    "L": [0x7F, 0x40, 0x40, 0x40, 0x40],
    "S": [0x46, 0x49, 0x49, 0x49, 0x31],
    "O": [0x3E, 0x41, 0x41, 0x41, 0x3E],
    "K": [0x7F, 0x08, 0x14, 0x22, 0x41],
    " ": [0, 0, 0, 0, 0],
}


def gpio_chip():
    # Pi 5 : le bloc RP1 a 54 lignes (GPIO0..53).
    for c in gpiod.ChipIter():
        if c.num_lines() == 54:
            return c
    raise SystemExit("pas de gpiochip à 54 lignes")


class Oled:
    def __init__(self):
        self.spi = spidev.SpiDev()
        self.spi.open(0, 0)
        self.spi.max_speed_hz = 8000000
        self.spi.mode = 0
        self.lines = gpio_chip().get_lines([DC, RST])
        self.lines.request(consumer="oled_test", type=gpiod.LINE_REQ_DIR_OUT, default_vals=[0, 1])

    def reset(self):
        self.lines.set_values([0, 0])
        time.sleep(0.01)
        self.lines.set_values([0, 1])
        time.sleep(0.01)

    def cmd(self, *b):
        self.lines.set_values([0, 1])
        self.spi.writebytes(list(b))

    def data(self, b):
        self.lines.set_values([1, 1])
        for i in range(0, len(b), 4096):
            self.spi.writebytes(b[i:i + 4096])

    def init(self):
        self.reset()
        self.cmd(0xAE)                 # éteint
        self.cmd(0xD5, 0xA0)           # horloge
        self.cmd(0xA8, 0x3F)           # 64 lignes
        self.cmd(0xD3, 0x00)           # décalage
        self.cmd(0x40)                 # ligne de départ
        self.cmd(0xA1)                 # colonnes inversées
        self.cmd(0xC8)                 # lignes inversées
        self.cmd(0xDA, 0x12)           # broches COM
        self.cmd(0x81, 0x80)           # contraste
        self.cmd(0xD9, 0x22)           # précharge
        self.cmd(0xDB, 0x34)           # VCOMH
        self.cmd(0xA4)                 # affiche la RAM
        self.cmd(0xA6)                 # normal (pas inversé)
        self.cmd(0x20, 0x00)           # adressage horizontal
        self.cmd(0xAF)                 # allume

    def show(self, fb):
        self.cmd(0x21, 0, W - 1)
        self.cmd(0x22, 0, H // 8 - 1)
        self.data(fb)


def pixel(fb, x, y):
    if 0 <= x < W and 0 <= y < H:
        fb[(y // 8) * W + x] |= 1 << (y % 8)


def text(fb, x, y, s, scale):
    for ch in s:
        for cx, col in enumerate(FONT[ch]):
            for cy in range(7):
                if col >> cy & 1:
                    for dx in range(scale):
                        for dy in range(scale):
                            pixel(fb, x + cx * scale + dx, y + cy * scale + dy)
        x += 6 * scale


def main():
    o = Oled()
    if len(sys.argv) > 1 and sys.argv[1] == "off":
        o.reset()
        o.cmd(0xAE)
        return 0
    o.init()
    fb = [0] * (W * H // 8)
    for x in range(W):
        pixel(fb, x, 0)
        pixel(fb, x, H - 1)
    for y in range(H):
        pixel(fb, 0, y)
        pixel(fb, W - 1, y)
    for i in range(10):              # petits coins en diagonale
        pixel(fb, 2 + i, 2 + i)
        pixel(fb, W - 3 - i, 2 + i)
        pixel(fb, 2 + i, H - 3 - i)
        pixel(fb, W - 3 - i, H - 3 - i)
    text(fb, 10, 18, "DLS OK", 3)
    o.show(fb)
    print("image envoyée")
    return 0


if __name__ == "__main__":
    sys.exit(main())
