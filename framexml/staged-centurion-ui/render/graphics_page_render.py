#!/usr/bin/env python3
"""Preview Video > Effects > Centurion Graphics (framexml/CenturionGraphics.lua,
2026-12-19) in the real 648x520 options frame, panel area 413x428.

Positions follow the Lua's anchors: title (16,-16), subtitle 8 under it (24 tall),
master switch 10 under that, two columns 200 apart; checkboxes are 26 tall with
2 between, section headers 14 under the control above, sliders 18 under their box.
"""
import os
import sys

import gamepad_render as gr
from gamepad_render import Canvas, art, checkbox, slider, chrome_buttons, GOLD, WHITE, GREYT, S, HERE
from centurion_pages_render import header, section, overflow_guard, PX, PY, PW, PH

W, H = 648, 520
gr.W, gr.H = W, H


def frame(c, selected='Centurion Graphics'):
    bg = art('UI-DialogBox-Background.png')
    for yy in range(0, H, 64):
        for xx in range(0, W, 64):
            c.blit(bg, xx, yy, 64, 64)
    c.border(0, 0, W, H, 'UI-DialogBox-Border.png', 32)
    c.blit(art('UI-DialogBox-Header.png'), W / 2 - 128, -12, 256, 64)
    c.text('Video Options', W / 2, 2, 12, GOLD, anchor='ma')
    c.border(22, 40, 175, 429, 'UI-Tooltip-Border.png', 16, bg=(10, 10, 10, 200))
    c.text('Resolution', 30, 50, 10, GOLD)
    c.blit(art('UI-MinusButton-Up.png'), 180, 64.3, 12, 12)
    c.text('Effects', 30, 65.3, 10, GOLD)
    for i, name in enumerate(('Centurion Graphics', 'Centurion World')):
        y = 80.6 + i * 15.3
        if name == selected:
            c.rect(28, y - 2, 162, 14, (60, 60, 140, 160))
        c.text(name, 38, y, 8, WHITE)
    c.border(PX, PY, PW, PH, 'UI-Tooltip-Border.png', 16, bg=(10, 10, 10, 200))


def page(c, on):
    x0, y0 = PX, PY
    c.text('Centurion Graphics', x0 + 16, y0 + 16, 16, GOLD)
    c.wrap("Centurion's own lighting and image effects, on top of the game's. Every change takes effect at once.",
           x0 + 16, y0 + 40, 10, WHITE, PW - 40)
    y = y0 + 74
    checkbox(c, x0 + 14, y, 'Centurion graphics', on)
    # left column
    lx, rx = x0 + 14, x0 + 214
    hy = y + 26 + 14
    section(c, lx, hy, 'Lighting')
    y = hy + 18
    for label in ('Ambient occlusion', 'Sun shadows', 'Contact shadows'):
        checkbox(c, lx, y, label, True, enabled=on)
        y += 28
    section(c, lx, y + 12, 'Edges')
    y += 12 + 18
    for label in ('Anti-aliasing', 'Sharpening'):
        checkbox(c, lx, y, label, True, enabled=on)
        y += 28
    slider(c, lx + 6, y + 16, 'Sharpening strength', '', 'Low', 'High', enabled=on, w=160)
    # right column
    section(c, rx, hy, 'Look')
    y = hy + 18
    for label in ('Filmic tone mapping', 'Color grading', 'Auto exposure', 'Bloom'):
        checkbox(c, rx, y, label, True, enabled=on)
        y += 28
    slider(c, rx + 6, y + 16, 'Bloom strength', '', 'Low', 'High', enabled=on, w=160)
    # View: header 26 under the Bloom bar (bar = baseline+2 .. +19), slider bar
    # 18 under the 12-tall header; never greyed (it is the game's farclip).
    vy = y + 16 + 19 + 26
    section(c, rx, vy, 'View')
    slider(c, rx + 6, vy + 12 + 18 - 2, 'View distance', '2500 yd', 'Near', 'Far', enabled=True, w=160)


def page_world(c, on):
    """framexml/CenturionWorld.lua: no master switch here (it stays on the first
    page); the Lights header 14 under the 24-tall subtitle."""
    x0, y0 = PX, PY
    c.text('Centurion World', x0 + 16, y0 + 16, 16, GOLD)
    c.wrap("Lights and the world around you. Needs Centurion graphics on (Centurion Graphics page).",
           x0 + 16, y0 + 40, 10, WHITE, PW - 40)
    lx = x0 + 16
    hy = y0 + 40 + 24 + 14
    section(c, lx, hy, 'Lights')
    y = hy + 18
    checkbox(c, lx - 2, y, 'Point lights', True, enabled=on)
    y += 28
    slider(c, lx + 4, y + 16, 'Light strength', '', 'Low', 'High', enabled=on, w=160)


def render_world(out, on=True):
    c = Canvas()
    frame(c, 'Centurion World')
    page_world(c, on)
    chrome_buttons(c)
    overflow_guard(c)
    c.im.convert('RGB').save(out)
    print('wrote', out)


def render(out, on=True):
    c = Canvas()
    frame(c)
    page(c, on)
    chrome_buttons(c)
    overflow_guard(c)
    c.im.convert('RGB').save(out)
    print('wrote', out)


if __name__ == '__main__':
    render(os.path.join(HERE, 'centurion_graphics_preview.png'), True)
    render(os.path.join(HERE, 'centurion_graphics_off_preview.png'), False)
    render_world(os.path.join(HERE, 'centurion_world_preview.png'), True)
    render_world(os.path.join(HERE, 'centurion_world_off_preview.png'), False)
