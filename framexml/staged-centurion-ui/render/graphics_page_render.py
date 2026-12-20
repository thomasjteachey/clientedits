#!/usr/bin/env python3
"""Preview Video Options > Centurion Graphics (framexml/CenturionGraphics.lua and
CenturionWorld.lua, 2026-12-19) in the real 648x520 options frame, panel area 413x428.

Centurion Graphics is a top-level entry right below Effects, with three subpages:
Lighting, Image and World. One picture per page (on), plus the top page with the
master switch off.

Positions follow the Lua's anchors: title (16,-16), subtitle 8 under it (24 tall);
a page's first header 14 under the subtitle (the top page: master switch 10 under
it); two columns 200 apart; checkboxes are 26 tall with 2 between, section headers
14 under the control above, sliders 18 under their box.
"""
import os
import sys

import gamepad_render as gr
from gamepad_render import Canvas, art, checkbox, slider, chrome_buttons, GOLD, WHITE, GREYT, S, HERE
from centurion_pages_render import header, section, overflow_guard, PX, PY, PW, PH

W, H = 648, 520
gr.W, gr.H = W, H

# (name, indent): the category list as VideoOptionsFrame shows it
CATEGORIES = [('Resolution', 0), ('Effects', 0), ('Centurion Graphics', 0),
              ('Lighting', 1), ('Image', 1), ('World', 1), ('Sky', 1)]


def frame(c, selected):
    bg = art('UI-DialogBox-Background.png')
    for yy in range(0, H, 64):
        for xx in range(0, W, 64):
            c.blit(bg, xx, yy, 64, 64)
    c.border(0, 0, W, H, 'UI-DialogBox-Border.png', 32)
    c.blit(art('UI-DialogBox-Header.png'), W / 2 - 128, -12, 256, 64)
    c.text('Video Options', W / 2, 2, 12, GOLD, anchor='ma')
    c.border(22, 40, 175, 429, 'UI-Tooltip-Border.png', 16, bg=(10, 10, 10, 200))
    for i, (name, indent) in enumerate(CATEGORIES):
        y = 50 + i * 15.3
        if name == selected:
            c.rect(28, y - 2, 162, 14, (60, 60, 140, 160))
        if indent:
            c.text(name, 38, y, 8, WHITE)
        else:
            c.text(name, 30, y, 10, GOLD)
        if name == 'Centurion Graphics':
            c.blit(art('UI-MinusButton-Up.png'), 180, y - 1, 12, 12)
    c.border(PX, PY, PW, PH, 'UI-Tooltip-Border.png', 16, bg=(10, 10, 10, 200))


def top(c, title, sub):
    x0, y0 = PX, PY
    c.text(title, x0 + 16, y0 + 16, 16, GOLD)
    c.wrap(sub, x0 + 16, y0 + 40, 10, WHITE, PW - 40)
    return x0 + 14, x0 + 214, y0 + 40 + 24 + 14      # left, right column, first header


def page_main(c, on):
    x0, y0 = PX, PY
    top(c, 'Centurion Graphics',
        "Centurion's own lighting and image effects, on top of the game's. Every change takes effect at once.")
    y = y0 + 74
    checkbox(c, x0 + 14, y, 'Centurion graphics', on)
    hy = y + 26 + 14
    section(c, x0 + 16, hy, 'Pages')
    gy = hy + 12 + 6
    for name, what in (('Lighting', 'ambient occlusion, sun and contact shadows'),
                       ('Image', 'anti-aliasing, sharpening, tone mapping, color grading, exposure, bloom'),
                       ('World', 'lights from torches, fires and spells; realistic water; height fog, soft particles'),
                       ('Sky', "a glowing sky in each zone's colors, clouds, distance haze")):
        w = c.text(name, x0 + 16, gy, 9, GOLD)
        c.wrap(what, x0 + 16 + w + 6, gy, 9, WHITE, PW - 56 - w)
        gy += 21
    vy = hy + 12 + 6 + 78 + 10
    section(c, x0 + 16, vy, 'View')
    # never greyed (it is the game's farclip)
    slider(c, x0 + 20, vy + 12 + 18 - 2, 'View distance', '2500 yd', 'Near', 'Far', enabled=True, w=160)
    slider(c, x0 + 220, vy + 12 + 18 - 2, 'Grass density', '256', 'Low', 'High', enabled=True, w=160)
    slider(c, x0 + 20, vy + 12 + 66 - 2, 'Object detail', '300%', 'Low', 'High', enabled=True, w=160)
    slider(c, x0 + 220, vy + 12 + 66 - 2, 'Grass distance', '300 yd', 'Low', 'High', enabled=True, w=160)


def page_lighting(c, on):
    lx, rx, hy = top(c, 'Lighting', 'Shadows, occlusion and surface detail from the sun, the moon and everything nearby.')
    section(c, lx + 2, hy, 'Shadows')
    y = hy + 18
    for label in ('Ambient occlusion', 'Sun shadows', 'Contact shadows'):
        checkbox(c, lx, y, label, True, enabled=on)
        y += 28
    # under them: the shadow quality slider, owned by Sun shadows (1 Low, 2 High, 3 Ultra)
    slider(c, lx + 6, y + 16, 'Sun shadow quality', 'High', 'Low', 'Ultra', enabled=on, w=160)
    section(c, rx + 2, hy, 'Light')
    checkbox(c, rx, hy + 18, 'Bounced light', True, enabled=on)
    # below it: Surfaces (src/materials.cpp), header 14 px under the box
    sy = hy + 18 + 26 + 14
    section(c, rx + 2, sy, 'Surfaces')
    checkbox(c, rx, sy + 18, 'Surface detail', True, enabled=on)
    slider(c, rx + 6, sy + 18 + 28 + 16, 'Bump strength', '', 'Low', 'High', enabled=on, w=160)
    slider(c, rx + 6, sy + 18 + 28 + 60, 'Shine', '', 'Low', 'High', enabled=on, w=160)
    # and Texture normal maps (src/normalmaps.cpp), 104 px under the Surface detail box
    checkbox(c, rx, sy + 18 + 26 + 104, 'Texture normal maps', True, enabled=on)


def page_image(c, on):
    lx, rx, hy = top(c, 'Image', 'How the finished frame looks: its edges, its contrast and colour, and its glow.')
    section(c, lx + 2, hy, 'Edges')
    y = hy + 18
    for label in ('Anti-aliasing', 'Sharpening'):
        checkbox(c, lx, y, label, True, enabled=on)
        y += 28
    slider(c, lx + 6, y + 16, 'Sharpening strength', '', 'Low', 'High', enabled=on, w=160)
    slider(c, lx + 6, y + 60, 'Brightness', '', 'Low', 'High', enabled=on, w=160)
    slider(c, lx + 6, y + 104, 'Contrast', '', 'Low', 'High', enabled=on, w=160)
    slider(c, lx + 6, y + 148, 'Render scale', '77%', '50%', '100%', enabled=on, w=160)
    assert y + 148 + 17 + 12 <= PY + PH, 'left column runs off the panel'
    section(c, rx + 2, hy, 'Look')
    y = hy + 18
    for label in ('Filmic tone mapping', 'Color grading', 'Auto exposure', 'Bloom'):
        checkbox(c, rx, y, label, True, enabled=on)
        y += 28
    slider(c, rx + 6, y + 16, 'Bloom strength', '', 'Low', 'High', enabled=on, w=160)
    section(c, rx + 2, y + 64, 'Units')
    checkbox(c, rx, y + 82, 'Outline target and mouseover', True, enabled=on)


def page_world(c, on):
    lx, rx, hy = top(c, 'World', 'Lights and the world around you. Needs Centurion graphics on (the page above).')
    section(c, lx + 2, hy, 'Lights')
    y = hy + 18
    checkbox(c, lx, y, 'Point lights', True, enabled=on)
    y += 28
    slider(c, lx + 6, y + 16, 'Light strength', '', 'Low', 'High', enabled=on, w=160)
    # below it: Air (src/atmosphere.cpp), anchored 26 px under the slider
    ay = y + 16 + 17 + 26
    section(c, lx + 2, ay, 'Air')
    y = ay + 18
    for label in ('Height fog', 'Soft particles', 'Sun shafts and glow'):
        checkbox(c, lx, y, label, True, enabled=on)
        y += 28
    slider(c, lx + 6, y + 16, 'Shaft strength', '', 'Low', 'High', enabled=on, w=160)
    overflow = y + 16 + 17 + 12
    assert overflow <= PY + PH, 'left column runs off the panel: %d > %d' % (overflow, PY + PH)
    # right column: Water (src/water.cpp)
    section(c, rx + 2, hy, 'Water')
    y = hy + 18
    for label in ('Realistic water', 'Reflections'):
        checkbox(c, rx, y, label, True, enabled=on)
        y += 28
    slider(c, rx + 6, y + 16, 'Wave strength', '', 'Low', 'High', enabled=on, w=160)
    y += 16 + 17 + 18
    for label in ('Ripples and wakes', 'Underwater view'):
        checkbox(c, rx, y, label, True, enabled=on)
        y += 28
    y += 12
    section(c, rx + 2, y, 'Weather')
    y += 18
    checkbox(c, rx, y, 'Heavier rain and snow', True, enabled=on)
    y += 28
    slider(c, rx + 6, y + 16, 'Rain and snow amount', '', 'Low', 'High', enabled=on, w=160)
    y += 16 + 17 + 14
    checkbox(c, rx, y, 'Wet ground', True, enabled=on)
    assert y + 28 <= PY + PH, 'right column runs off the panel: %d > %d' % (y + 28, PY + PH)



def page_sky(c, on):
    lx, rx, hy = top(c, 'Sky', 'The sky above and the air between you and the horizon. Needs Centurion graphics on.')
    section(c, lx + 2, hy, 'Sky')
    y = hy + 18
    for label in ('Realistic sky', 'Clouds'):
        checkbox(c, lx, y, label, True, enabled=on)
        y += 28
    slider(c, lx + 6, y + 16, 'Cloud amount', '', 'Low', 'High', enabled=on, w=160)
    section(c, rx + 2, hy, 'Distance')
    y = hy + 18
    checkbox(c, rx, y, 'Distance haze', True, enabled=on)
    y += 28
    slider(c, rx + 6, y + 16, 'Haze strength', '', 'Low', 'High', enabled=on, w=160)


PAGES = {'Centurion Graphics': page_main, 'Lighting': page_lighting, 'Image': page_image, 'World': page_world, 'Sky': page_sky}


def render(out, selected, on=True):
    c = Canvas()
    frame(c, selected)
    PAGES[selected](c, on)
    chrome_buttons(c)
    overflow_guard(c)
    c.im.convert('RGB').save(out)
    print('wrote', out)


if __name__ == '__main__':
    render(os.path.join(HERE, 'centurion_graphics_preview.png'), 'Centurion Graphics', True)
    render(os.path.join(HERE, 'centurion_graphics_off_preview.png'), 'Centurion Graphics', False)
    render(os.path.join(HERE, 'centurion_lighting_preview.png'), 'Lighting', True)
    render(os.path.join(HERE, 'centurion_image_preview.png'), 'Image', True)
    render(os.path.join(HERE, 'centurion_world_preview.png'), 'World', True)
    render(os.path.join(HERE, 'centurion_world_off_preview.png'), 'World', False)
    render(os.path.join(HERE, 'centurion_sky_preview.png'), 'Sky', True)
    render(os.path.join(HERE, 'centurion_sky_off_preview.png'), 'Sky', False)
