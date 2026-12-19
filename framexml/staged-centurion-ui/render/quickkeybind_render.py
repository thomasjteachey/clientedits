#!/usr/bin/env python3
"""Preview Quick Keybind Mode (framexml/CenturionQuickKeybind.lua).

1. quickkeybind_page_preview.png: Interface > Game > Centurion with the new
   "Key Bindings" heading and button, inside the 3.3.5 Interface Options frame.
2. quickkeybind_mode_preview.png: the mode over a real screenshot of the owner's
   client (3440x1440, uiScale 0.78 -> 1.4625 px per UI unit): the window at
   TOP -110, every action button tinted, the binder glow + tooltip over button 2.

Geometry comes from the Lua anchors; art and fonts are the client's own.
"""
import os
from PIL import Image, ImageDraw, ImageFilter

import gamepad_render as gp

HERE = os.path.dirname(os.path.abspath(__file__))
SHOT = os.path.join(HERE, '..', '..', '..', '..', 'clients', 'centurion', 'Screenshots',
                    'WoWScrnShot_121626_174143.jpg')


def button(c, x, y, w, label):
    c.blit(gp.art('UI-Panel-Button-Up.png'), x, y, w, 22, crop=(0.0, 0.0, 0.625, 0.6875))
    c.text(label, x + w / 2, y + 11, 12, gp.GOLD, anchor='mm')


def options_page(out):
    c = gp.Canvas()
    W, H = gp.W, gp.H
    bg = gp.art('UI-DialogBox-Background.png')
    for yy in range(0, H, 64):
        for xx in range(0, W, 64):
            c.blit(bg, xx, yy, 64, 64)
    c.border(0, 0, W, H, 'UI-DialogBox-Border.png', 32)
    c.blit(gp.art('UI-DialogBox-Header.png'), W / 2 - 128, -12, 256, 64)
    c.text('Interface Options', W / 2, 2, 12, gp.GOLD, anchor='ma')
    c.text('Game', 40, 30, 12, gp.WHITE)
    c.text('AddOns', 100, 30, 12, gp.GOLD)
    c.border(22, 40, 175, 570, 'UI-Tooltip-Border.png', 16, bg=(10, 10, 10, 200))
    cats = ['Controls', 'Combat', 'Display', 'Objectives', 'Social', 'Action Bars',
            'Names', 'Combat Text', 'Status Text', 'Party & Raid', 'Camera', 'Mouse',
            'Help', 'Languages', 'Centurion']
    y = 50
    for name in cats:
        if name == 'Centurion':
            c.rect(30, y - 2, 160, 16, (60, 60, 140, 160))
            c.blit(gp.art('UI-MinusButton-Up.png'), 30, y - 1, 14, 14)
            c.text(name, 48, y, 12, gp.WHITE)
        else:
            c.text(name, 48, y, 12, gp.GOLD)
        y += 18
    for sub in ('Gamepad', 'Gamepad Buttons'):
        c.text(sub, 60, y, 12, gp.GOLD)
        y += 18

    px, py, pw = 213, 40, 623
    c.border(px, py, pw, 570, 'UI-Tooltip-Border.png', 16, bg=(10, 10, 10, 200))
    # CenturionNameTags.lua
    c.text('Centurion', px + 16, py + 16, 16, gp.GOLD)
    c.text('Options for the Centurion client.', px + 16, py + 40, 10, gp.WHITE)
    cy = py + 40 + 10 + 16
    cx = px + 16 - 2
    gp.checkbox(c, cx, cy, 'Show World, Tournament and Bot above player names', True)
    c.text('Which kind of character each player is. Takes effect at once and is remembered.',
           cx + 26, cy + 26 + 2, 10, gp.GREYT)
    # CenturionQuickKeybind.lua: heading at check BOTTOMLEFT +2,-36
    hy = cy + 26 + 36
    c.text('Key Bindings', cx + 2, hy, 12, gp.GOLD)
    by = hy + 12 + 10
    button(c, cx + 2, by, 170, 'Quick Keybind Mode')
    c.text('Bind keys by pointing at your action buttons, spells and macros.',
           cx + 2 + 170 + 12, by + 11, 10, gp.WHITE, anchor='lm')
    gp.chrome_buttons(c)
    c.im.convert('RGB').save(out)
    print('wrote', out)


def mode_shot(out):
    shot = Image.open(SHOT).convert('RGBA')
    k = 1440 / (768 / 0.78)          # px per UI unit
    gp.S = k
    gp.W, gp.H = int(3440 / k) + 1, int(1440 / k) + 1
    c = gp.Canvas.__new__(gp.Canvas)
    c.im = shot.copy()
    c.d = ImageDraw.Draw(c.im)

    # main action bar (measured on the screenshot): 12 buttons, 61.4 px apart
    tint = Image.new('RGBA', shot.size, (0, 0, 0, 0))
    td = ImageDraw.Draw(tint)
    boxes = []
    for i in range(12):
        x0 = 985 + i * 61.4
        boxes.append((x0, 1382, x0 + 53, 1435))
        td.rectangle(boxes[-1], fill=(64, 140, 255, 70))
    # the bottom-left bar is off in this client; only the main bar shows
    c.im = Image.alpha_composite(c.im, tint)

    # binder glow over Action Button 2
    g = Image.new('RGBA', shot.size, (0, 0, 0, 0))
    gd = ImageDraw.Draw(g)
    bx0, by0, bx1, by1 = boxes[1]
    gd.rectangle((bx0 + 3, by0 + 3, bx1 - 3, by1 - 3), outline=(255, 255, 220, 255), width=6)
    g = g.filter(ImageFilter.GaussianBlur(3))
    c.im = Image.alpha_composite(c.im, g)
    c.d = ImageDraw.Draw(c.im)

    # tooltip ANCHOR_RIGHT of the binder (drawn in UI units)
    tw = c.d.textlength('Press a key to bind it. Escape clears it.', font=gp.font(12)) / k + 22
    th = 70
    tx, ty = bx1 / k, by0 / k - th     # ANCHOR_RIGHT: BOTTOMLEFT on the owner's TOPRIGHT
    c.border(tx, ty, tw, th, 'UI-Tooltip-Border.png', 16, bg=(0, 0, 0, 230))
    c.text('Action Button 2', tx + 10, ty + 10, 14, gp.WHITE)
    c.text('Q, 2', tx + 10, ty + 29, 12, gp.GOLD)
    c.text('Press a key to bind it. Escape clears it.', tx + 10, ty + 45, 12, gp.GREYT)

    # the mode's window: 440x132 at TOP 0,-110
    W = gp.W
    fx, fy, fw, fh = W / 2 - 220, 110, 440, 132
    bg = gp.art('UI-DialogBox-Background.png')
    for yy in range(int(fy) + 11, int(fy + fh) - 11, 32):
        for xx in range(int(fx) + 11, int(fx + fw) - 12, 32):
            c.blit(bg, xx, yy, min(32, fx + fw - 12 - xx), min(32, fy + fh - 11 - yy),
                   crop=(0, 0, min(32, fx + fw - 12 - xx) / 32, min(32, fy + fh - 11 - yy) / 32))
    c.border(fx, fy, fw, fh, 'UI-DialogBox-Border.png', 32)
    c.blit(gp.art('UI-DialogBox-Header.png'), W / 2 - 150, fy - 12, 300, 64)
    c.text('Quick Keybind Mode', W / 2, fy + 1, 12, gp.GOLD, anchor='ma')
    help_ = ('Point at an action button, spell or macro and press a key or mouse button '
             'to bind it. Escape clears the button you point at.')
    f = gp.font(12)
    words, lines, cur = help_.split(' '), [], ''
    for w in words:
        t = (cur + ' ' + w).strip()
        if c.d.textlength(t, font=f) / k > fw - 44 and cur:
            lines.append(cur)
            cur = w
        else:
            cur = t
    lines.append(cur)
    for i, line in enumerate(lines):
        c.text(line, W / 2, fy + 28 + i * 14, 12, gp.WHITE, anchor='ma')
    oy = fy + 28 + len(lines) * 14 + 8
    c.text('Q now runs Action Button 2 (it ran Action Button 5).', W / 2, oy, 10, gp.GOLD, anchor='ma')
    button(c, W / 2 - 4 - 110, fy + fh - 18 - 22, 110, 'Okay')
    button(c, W / 2 + 4, fy + fh - 18 - 22, 110, 'Cancel')

    # crop to the middle of the screen so the details read
    crop = c.im.crop((620, 0, 2820, 1440)).convert('RGB')
    crop = crop.resize((1650, 1080), Image.LANCZOS)
    crop.save(out)
    print('wrote', out)


if __name__ == '__main__':
    options_page(os.path.join(HERE, 'quickkeybind_page_preview.png'))
    mode_shot(os.path.join(HERE, 'quickkeybind_mode_preview.png'))
