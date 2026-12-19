#!/usr/bin/env python3
"""Preview of Edit Mode (framexml/CenturionEditMode.lua) over a real 3440x1440
Centurion screenshot: grid, the blue box of every HUD frame (Action Bar 2
selected), the Edit Mode window and the selected bar's settings window.

Geometry is in UI units with y measured down from the top of the screen. The
screenshot's UI scale was measured off its action bar: 12 buttons + 11 gaps
(498 units) span 731 pixels, so 1 unit = 1.4635 px and the screen is
2350.6 x 983.9 units. Frame boxes use the stock 3.3.5 anchors; the window
geometry follows the anchors in CenturionEditMode.lua.

usage: editmode_render.py <screenshot.jpg> <out.png>
"""
import os
import sys
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ART = os.path.join(HERE, 'art')
FONT = os.path.join(HERE, 'FRIZQT__.TTF')
K = 731 / 498
GOLD = (255, 209, 0, 255)
WHITE = (255, 255, 255, 255)
GREY = (128, 128, 128, 255)


def art(name):
    return Image.open(os.path.join(ART, name)).convert('RGBA')


class Canvas:
    def __init__(self, background):
        self.im = Image.open(background).convert('RGBA')
        self.W, self.H = self.im.width / K, self.im.height / K
        self.layer()

    def layer(self):
        """Translucent shapes go on their own layer, merged by flush()."""
        self.over = Image.new('RGBA', self.im.size, (0, 0, 0, 0))
        self.d = ImageDraw.Draw(self.over)

    def flush(self):
        self.im.alpha_composite(self.over)
        self.layer()

    def box(self, x, y, w, h, fill=None, outline=None, width=1):
        x0, y0 = x * K, y * K
        self.d.rectangle((x0, y0, max(x0, (x + w) * K - 1), max(y0, (y + h) * K - 1)), fill=fill)
        if outline:
            for i in range(max(1, int(width * K))):
                self.d.rectangle((x * K + i, y * K + i, (x + w) * K - 1 - i, (y + h) * K - 1 - i), outline=outline)

    def blit(self, image, x, y, w, h, crop=None):
        self.flush()
        if crop:
            l, t, r, b = crop
            image = image.crop((int(l * image.width), int(t * image.height),
                                int(r * image.width), int(b * image.height)))
        image = image.resize((max(1, int(w * K)), max(1, int(h * K))), Image.LANCZOS)
        self.im.alpha_composite(image, (int(x * K), int(y * K)))

    def font(self, size):
        return ImageFont.truetype(FONT, int(round(size * K)))

    def text(self, s, x, y, size, colour, anchor='la'):
        f = self.font(size)
        self.d.text((x * K + 2, y * K + 2), s, font=f, fill=(0, 0, 0, 255), anchor=anchor)
        self.d.text((x * K, y * K), s, font=f, fill=colour, anchor=anchor)
        return self.d.textlength(s, font=f) / K

    def width(self, s, size):
        return self.d.textlength(s, font=self.font(size)) / K

    def wrap(self, s, x, y, size, colour, width, spacing=2, centre=False):
        lines, cur = [], ''
        for word in s.split(' '):
            t = (cur + ' ' + word).strip()
            if self.width(t, size) > width and cur:
                lines.append(cur)
                cur = word
            else:
                cur = t
        lines.append(cur)
        for i, line in enumerate(lines):
            if centre:
                self.text(line, x + width / 2, y + i * (size + spacing), size, colour, anchor='ma')
            else:
                self.text(line, x, y + i * (size + spacing), size, colour)
        return len(lines) * (size + spacing) - spacing

    def edge(self, x, y, w, h, tex, edge, bg=None):
        """Backdrop edge file: 8 slices side by side (L R T B TL TR BL BR)."""
        if bg:
            self.box(x + 4, y + 4, w - 8, h - 8, fill=bg)
            self.flush()
        e = art(tex)
        for yy in range(int(y + edge), int(y + h - edge), edge):
            hh = min(edge, y + h - edge - yy)
            self.blit(e, x, yy, edge, hh, crop=(0, 0, 1 / 8, hh / edge))
            self.blit(e, x + w - edge, yy, edge, hh, crop=(1 / 8, 0, 2 / 8, hh / edge))
        top = e.crop((2 * e.width // 8, 0, 3 * e.width // 8, e.height)).rotate(90, expand=True)
        bot = e.crop((3 * e.width // 8, 0, 4 * e.width // 8, e.height)).rotate(90, expand=True)
        for xx in range(int(x + edge), int(x + w - edge), edge):
            ww = min(edge, x + w - edge - xx)
            self.blit(top, xx, y, ww, edge, crop=(0, 0, ww / edge, 1))
            self.blit(bot, xx, y + h - edge, ww, edge, crop=(0, 0, ww / edge, 1))
        for i, (cx, cy) in enumerate(((x, y), (x + w - edge, y), (x, y + h - edge), (x + w - edge, y + h - edge))):
            self.blit(e, cx, cy, edge, edge, crop=((4 + i) / 8, 0, (5 + i) / 8, 1))


# ------------------------------------------------------------------ widgets
def dialog(c, x, y, w, h, title):
    bg = art('UI-DialogBox-Background.png')
    for yy in range(int(y + 11), int(y + h - 11), 32):
        for xx in range(int(x + 11), int(x + w - 12), 32):
            ww, hh = min(32, x + w - 12 - xx), min(32, y + h - 11 - yy)
            c.blit(bg, xx, yy, ww, hh, crop=(0, 0, ww / 32, hh / 32))
    c.edge(x, y, w, h, 'UI-DialogBox-Border.png', 32)
    c.blit(art('UI-DialogBox-Header.png'), x + w / 2 - 128, y - 12, 256, 64)
    c.text(title, x + w / 2, y + 2, 12, GOLD, anchor='ma')
    # close button (drawn plainly)
    c.box(x + w - 30, y + 8, 18, 18, fill=(120, 15, 10, 255), outline=(200, 160, 60, 255))
    c.text('x', x + w - 21, y + 16, 12, WHITE, anchor='mm')
    c.flush()


def button(c, x, y, w, h, label, enabled=True):
    c.blit(art('UI-Panel-Button-Up.png'), x, y, w, h, crop=(0, 0, 0.625, 0.6875))
    c.text(label, x + w / 2, y + h / 2 + 1, 12, GOLD if enabled else GREY, anchor='mm')
    c.flush()


def check(c, x, y, label, on, size=10):
    c.blit(art('UI-CheckBox-Up.png'), x, y, 26, 26)
    if on:
        c.blit(art('UI-CheckBox-Check.png'), x, y, 26, 26)
    c.text(label, x + 26, y + 13, size, GOLD, anchor='lm')
    c.flush()


def dropdown(c, x, y, w, text, grey_suffix=None):
    """x, y = top left of the visible box (the template's 16 px transparent cap
    is already skipped); w = UIDropDownMenu_SetWidth."""
    c.edge(x, y, w + 10, 24, 'UI-Tooltip-Border.png', 16, bg=(8, 8, 8, 230))
    tx = x + 10
    tx += c.text(text, tx, y + 12, 12, WHITE, anchor='lm')
    if grey_suffix:
        c.text(grey_suffix, tx + 4, y + 12, 12, GREY, anchor='lm')
    # the arrow button
    ax = x + w - 14
    c.box(ax, y + 2, 20, 20, fill=(70, 10, 5, 255), outline=(190, 150, 50, 255))
    c.d.polygon([((ax + 5) * K, (y + 9) * K), ((ax + 15) * K, (y + 9) * K), ((ax + 10) * K, (y + 15) * K)],
                fill=GOLD)
    c.flush()


def slider(c, x, y, w, label, value, lo, hi, frac):
    """x, y = slider TOPLEFT (17 tall): label above, Low/High below."""
    lw = c.width(label + ': ', 10)
    vw = c.width(value, 10)
    start = x + w / 2 - (lw + vw) / 2
    c.text(label + ': ', start, y - 2, 10, GOLD, anchor='ls')
    c.text(value, start + lw, y - 2, 10, WHITE, anchor='ls')
    c.edge(x, y, w, 17, 'UI-SliderBar-Border.png', 8, bg=(20, 20, 20, 255))
    c.blit(art('UI-SliderBar-Button-Horizontal.png'), x + 3 + frac * (w - 38), y - 7, 32, 32)
    c.text(lo, x + 2, y + 19, 10, WHITE)
    c.text(hi, x + w - 2, y + 19, 10, WHITE, anchor='ra')
    c.flush()


# ------------------------------------------------------------------ the scene
def frame_boxes(c):
    W, H = c.W, c.H
    bar = (W - 1024) / 2

    def b(left, bottom, w, h):          # stock anchors are bottom-left based
        return left, H - bottom - h, w, h
    return [
        ('Action Bar 1', b(bar, 0, 1024, 53)),
        ('Action Bar 2', b(bar + 8, 56, 498, 36)),
        ('Action Bar 3', b(bar + 518, 56, 498, 36)),
        ('Action Bar 4', b(W - 36, 98, 36, 498)),
        ('Action Bar 5', b(W - 79, 98, 36, 498)),
        ('Stance Bar', b(bar + 71, 101, 178, 30)),
        ('Pet Bar', b(bar + 336, 101, 372, 30)),
        ('Player Frame', (-19, 4, 232, 100)),
        ('Target Frame', (250, 4, 232, 100)),
        ('Focus Frame', (250, 240, 232, 100)),
        ('Party Frames', (10, 160, 128, 242)),
        ('Minimap', (W - 192, 0, 192, 192)),
        ('Buffs and Debuffs', (W - 180 - 304, 13, 304, 120)),
        ('Cast Bar', b(W / 2 - 97.5, 195, 195, 13)),
        ('Quest Tracker', (W - 93 - 204, 212, 204, 290)),
        ('Chat Frame', b(55, 135, 445, 250)),
    ]


def grid(c, spacing=40):
    W, H = c.W, c.H
    cx, cy = W / 2, H / 2
    k = 0
    while cx + k <= W:
        for x in {cx + k, cx - k}:
            c.box(x, 0, 2 if k == 0 else 1 / K, H, fill=(255, 77, 77, 140) if k == 0 else (255, 255, 255, 31))
        k += spacing
    k = 0
    while cy + k <= H:
        for y in {cy + k, cy - k}:
            c.box(0, y, W, 2 if k == 0 else 1 / K, fill=(255, 77, 77, 140) if k == 0 else (255, 255, 255, 31))
        k += spacing
    c.flush()


def overlays(c, selected):
    for name, (x, y, w, h) in frame_boxes(c):
        if name == selected:
            c.box(x, y, w, h, fill=(255, 191, 0, 77), outline=(255, 209, 0, 255))
        else:
            c.box(x, y, w, h, fill=(38, 115, 255, 56), outline=(89, 166, 255, 230))
        c.flush()
        lw = max(w - 4, 40)
        lines = c.wrap(name, x + w / 2 - lw / 2, 0, 12, (0, 0, 0, 0), lw)  # measure only
        c.layer()
        c.wrap(name, x + w / 2 - lw / 2, y + h / 2 - lines / 2, 12, WHITE, lw, centre=True)
        c.flush()


def manager(c):
    w, h = 330, 252
    x, y = c.W / 2 - w / 2, 70
    dialog(c, x, y, w, h, 'Edit Mode')
    lw = c.text('Layout', x + 24, y + 38, 12, GOLD)
    dropdown(c, x + 24 + lw - 6 + 18, y + 33, 190, 'Classic', '(default)')
    check(c, x + 20, y + 68, 'Show grid', True)
    slider(c, x + 20 + 26 + 150, y + 75, 120, 'Spacing', '40', '', '', 0.25)
    check(c, x + 20, y + 96, 'Snap to grid and frames', True)
    hy = y + 128
    hy += c.wrap('Drag a box to move that frame; click it for its settings. Hold Shift while dragging '
                 'to place it freely.', x + 24, hy, 10, WHITE, w - 48) + 6
    c.wrap('Classic is the standard layout. Change anything and save it under a new name.',
           x + 24, hy, 10, GREY, w - 48)
    c.flush()
    button(c, x + 22, y + h - 40, 130, 22, 'Revert Changes', enabled=False)
    button(c, x + w - 152, y + h - 40, 130, 22, 'Save', enabled=False)
    return x + w, y


def settings(c, x, y):
    # Action Bar 2: Show this bar, Bar visible, Size, Orientation, Rows, Icons, Padding
    rows = [('check',), ('choice',), ('slider',), ('choice',), ('slider',), ('slider',), ('slider',)]
    height = 30 + sum({'check': 30, 'choice': 36, 'slider': 57}[r[0]] for r in rows) + 48
    w = 300
    dialog(c, x, y, w, height, 'Action Bar 2')
    px, py = x + 24, y + 30
    yy = 0
    check(c, px - 4, py + yy + 2, 'Show this bar', True)
    yy += 30
    c.text('Bar visible', px, py + yy + 16, 10, GOLD, anchor='lm')
    dropdown(c, px + 58 + 16, py + yy + 6, 140, 'Always')
    yy += 36
    slider(c, px + 4, py + yy + 22, 230, 'Size', '100%', '50%', '200%', 1 / 3)
    yy += 57
    c.text('Orientation', px, py + yy + 16, 10, GOLD, anchor='lm')
    dropdown(c, px + 58 + 16, py + yy + 6, 140, 'Horizontal')
    yy += 36
    slider(c, px + 4, py + yy + 22, 230, 'Rows / columns', '1', '1', '12', 0)
    yy += 57
    slider(c, px + 4, py + yy + 22, 230, 'Icons', '12', '1', '12', 1)
    yy += 57
    slider(c, px + 4, py + yy + 22, 230, 'Icon padding', '6', '0', '16', 6 / 16)
    yy += 57
    button(c, x + w / 2 - 75, y + height - 40, 150, 22, 'Reset to Default')
    return height


def main(shot, out):
    c = Canvas(shot)
    grid(c)
    overlays(c, 'Action Bar 2')
    right, top = manager(c)
    settings(c, right + 6, top)
    c.im.convert('RGB').save(out)
    print('wrote', out, c.im.size)


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
