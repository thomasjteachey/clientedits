#!/usr/bin/env python3
"""Preview Interface > Game > Centurion itself (the top page), at the client's
real Interface Options size (648x520, panel 413x428, see centurion_pages_render.py).

The page is built by three files, top to bottom:
  CenturionNameTags.lua      title, subtitle, name marker checkbox + its note
  CenturionComboPoints.lua   "Combo points" header, dropdown, hint
  CenturionQuickKeybind.lua  "Key bindings" header, Quick Keybind Mode button, note
Positions follow their anchors (y grows downward from the panel's top).
The notes wrap to two lines because they now have a height (24).
"""
import os

import centurion_pages_render as cp
from gamepad_render import Canvas, art, checkbox, chrome_buttons, GOLD, WHITE, GREYT, HERE


def main_page(c, x0, y0, pw):
    c.text('Centurion', x0 + 16, y0 + 16, 16, GOLD)
    c.text('Options for the Centurion client.', x0 + 16, y0 + 40, 10, WHITE)
    right = x0 + pw - 32
    # name markers: check at subtitle BOTTOMLEFT -2,-16; note at check BOTTOMLEFT 26,-2
    cx, cy = x0 + 14, y0 + 66
    checkbox(c, cx, cy, 'Show World, Tournament and Bot above player names', True)
    c.wrap('Which kind of character each player is. Takes effect at once and is remembered.',
           cx + 26, cy + 28, 10, GREYT, right - (cx + 26))
    # combo points: header at check BOTTOMLEFT 2,-36; dropdown at header -16,-4; hint dropdown 18,-2
    hy = cy + 26 + 36
    c.text('Combo points', cx + 2, hy, 12, GOLD)
    dy = hy + 12 + 4
    cp.dropdown(c, cx + 2 - 16 + 12, dy + 4, '', 'Dynamic', w=200)
    c.wrap('Under your character frame while you have Unfinished Business, on your '
           "target's frame otherwise.", cx + 2 + 2, dy + 32 + 2, 10, GREYT, right - (cx + 4))
    # key bindings: header at dropdown BOTTOMLEFT 16,-38; button header 0,-8; note button 2,-4
    ky = dy + 32 + 38
    c.text('Key bindings', cx + 2, ky, 12, GOLD)
    by = ky + 12 + 8
    cp.button(c, cx + 2, by, 'Quick Keybind Mode', w=160)
    c.wrap('Point at an action button, spell or macro and press a key to bind it.',
           cx + 4, by + 22 + 4, 10, GREYT, right - (cx + 4))


def render(out):
    c = Canvas()
    x0, y0, pw = cp.frame(c, None)
    # highlight the top-level Centurion row (frame() only highlights sub-pages)
    y = 50 + 15.3 * (len(cp.CATEGORIES) - 1)
    c.rect(28, y - 2, 162, 14, (60, 60, 140, 160))
    c.text('Centurion', 30, y, 10, WHITE)
    main_page(c, x0, y0, pw)
    chrome_buttons(c)
    cp.overflow_guard(c)
    c.im.convert('RGB').save(out)
    print('wrote', out)


if __name__ == '__main__':
    render(os.path.join(HERE, 'centurion_main_preview.png'))
