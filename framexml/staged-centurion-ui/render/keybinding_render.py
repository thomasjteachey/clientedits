#!/usr/bin/env python3
"""Render the 3.3.5 Key Bindings window (Blizzard_BindingUI.xml, 640x512) from the
client's own art, with candidate places for a "Quick Keybind Mode" button.

Geometry from Blizzard_BindingUI.xml: six art pieces (256/256/128 wide, 256 tall);
header 400x64 at TOP -30,+12, text 13 below its top; labels COMMAND at 26,-35,
KEY1 185 right of it, KEY2 145 right of that; 17 rows of 25 from 27,-53 (description
170 wide, two 180x22 key buttons from x 175); character checkbox 20x20 at
TOPRIGHT -245,-12; output text at BOTTOM +52; Reset to Default 130x22 at
BOTTOMLEFT 10,21; Cancel 130x22 at BOTTOMRIGHT -50,21, Okay and Unbind Key
130 wide to its left. y grows downward.

usage: keybinding_render.py   -> keybinding_preview_<option>.png
"""
import os
import sys
from PIL import ImageDraw

import gamepad_render as gr
gr.W, gr.H = 640, 512
from gamepad_render import Canvas, art, GOLD, WHITE, GREYT, HERE

W, H = 640, 512
ROWS = [
    ('HEADER', 'Movement Keys'),
    ('Move Forward', 'W', 'Up Arrow'), ('Move Backward', 'S', 'Down Arrow'),
    ('Turn Left', 'A', 'Left Arrow'), ('Turn Right', 'D', 'Right Arrow'),
    ('Strafe Left', 'Q', None), ('Strafe Right', 'E', None), ('Jump', 'Space', None),
    ('Toggle Autorun', 'Num Lock', 'Middle Mouse'), ('Toggle Run/Walk', 'Num Pad /', None),
    ('HEADER', 'Chat'),
    ('Open Chat', 'Enter', None), ('Open Chat Slash', '/', None), ('Reply Whisper', 'R', None),
    ('Chat Page Up', 'Page Up', None), ('Chat Page Down', 'Page Down', None),
    ('Chat Bottom', 'SHIFT-Page Down', None),
]


def panel_button(c, x, y, w, label, colour=GOLD, size=12):
    c.blit(art('UI-Panel-Button-Up.png'), x, y, w, 22, crop=(0.0, 0.0, 0.625, 0.6875))
    c.text(label, x + w / 2, y + 11, size, colour, anchor='mm')


def window(option):
    c = Canvas()
    c.im.paste((40, 40, 40, 255), (0, 0, c.im.width, c.im.height))
    for name, x, y, w in (('TopLeft', 0, 0, 256), ('Top', 256, 0, 256), ('TopRight', 512, 0, 128),
                          ('BotLeft', 0, 256, 256), ('Bot', 256, 256, 256), ('BotRight', 512, 256, 128)):
        c.blit(art('UI-KeyBindingFrame-%s.png' % name), x, y, w, 256)
    c.blit(art('UI-DialogBox-Header.png'), W / 2 - 30 - 200, -12, 400, 64)
    c.text('Key Bindings', W / 2 - 30, -12 + 13 + 2, 12, GOLD, anchor='ma')
    # character specific checkbox
    cx = W - 245
    c.blit(art('UI-CheckBox-Up.png'), cx, 12, 20, 20)
    c.text('Character Specific Key Bindings', cx + 22, 22, 12, WHITE, anchor='lm')
    # column labels
    c.text('Command', 26, 35, 12, GOLD)
    kx1 = 26 + c.d.textlength('Command', font=gr.font(12)) / gr.S + 185
    c.text('Key 1', kx1, 35, 12, GOLD)
    c.text('Key 2', kx1 + c.d.textlength('Key 1', font=gr.font(12)) / gr.S + 145, 35, 12, GOLD)
    y = 53
    for row in ROWS:
        cy = y + 12.5
        if row[0] == 'HEADER':
            c.text(row[1], 27, cy, 12, WHITE, anchor='lm')
        else:
            c.text(row[0], 27, cy, 10, GOLD, anchor='lm')
            for k, key in enumerate(row[1:]):
                bx = 27 + 175 + k * 180
                panel_button(c, bx, cy - 11, 180, key or 'Not Bound',
                             colour=WHITE if key else GOLD, size=10)
        y += 23   # rows overlap by 2 (Binding2.. anchored 0,+2)
    # bottom row
    by = H - 21 - 22
    if option == 'B':
        # Reset to Default and the three right buttons narrower; the new one between
        panel_button(c, 10, by, 116, 'Reset to Default')
        panel_button(c, 126, by, 128, 'Quick Keybind Mode')
        bw = 108
    else:
        panel_button(c, 10, by, 130, 'Reset to Default')
        bw = 130
    x = W - 50 - bw
    for label in ('Cancel', 'Okay', 'Unbind Key'):
        panel_button(c, x, by, bw, label)
        x -= bw
    if option == 'A':
        # above Reset to Default, in the band of the output text
        panel_button(c, 10, H - 21 - 22 - 23, 130, 'Quick Keybind Mode')
    if option == 'C':
        # top left, under the frame's top edge, level with the checkbox
        panel_button(c, 20, 11, 130, 'Quick Keybind Mode', size=11)
    c.text('Key Bound Successfully', W / 2, H - 52, 12, GOLD, anchor='ms')
    return c


if __name__ == '__main__':
    for option in (sys.argv[1:] or ['stock', 'A', 'B']):
        out = os.path.join(HERE, 'keybinding_preview_%s.png' % option)
        window(option).im.convert('RGB').save(out)
        print('wrote', out)
