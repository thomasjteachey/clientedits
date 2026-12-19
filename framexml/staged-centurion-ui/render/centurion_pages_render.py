#!/usr/bin/env python3
"""Preview the proposed Centurion option sub-pages (Auction House, PvP, Interface)
that hold the settings of the addons moved into FrameXML (2026-12-19).

Same frame and widgets as gamepad_render.py. Values shown are the modules' real
defaults (CENTURION_AutoAuction `defaults`, CENTURION_Diminish `defaults`, ...).
Dropdowns and edit boxes are drawn plainly (no art pulled for them yet).
"""
import os

import gamepad_render as gr
from gamepad_render import (Canvas, art, checkbox, slider, chrome_buttons, font,
                            GOLD, WHITE, GREYT, S, HERE)

# The client's real InterfaceOptionsFrame (patch-enUS.MPQ InterfaceOptionsFrame.xml):
# 648x520, categories 175x429 at (22, -40), panel container 16 to their right,
# 22 from the right edge, same height: 413x428. (gamepad_render.py's 858x660
# was wrong; the first previews of these pages overflowed in the client.)
W, H = 648, 520
gr.W, gr.H = W, H
PX, PY, PW, PH = 213, 40, 413, 428

# InterfaceOptions_AddCategory puts every child straight under its parent, so
# the page registered last is listed first.
SUBPAGES = ['Auction House', 'PvP', 'Interface', 'Gamepad Buttons', 'Gamepad']
CATEGORIES = ['Controls', 'Combat', 'Display', 'Objectives', 'Social', 'ActionBars', 'Names',
              'Combat Text', 'Status Text', 'UnitFrames', 'Buffs and Debuffs', 'Camera', 'Mouse',
              'Features', 'Help', 'Centurion']


def frame(c, selected):
    bg = art('UI-DialogBox-Background.png')
    for yy in range(0, H, 64):
        for xx in range(0, W, 64):
            c.blit(bg, xx, yy, 64, 64)
    c.border(0, 0, W, H, 'UI-DialogBox-Border.png', 32)
    c.blit(art('UI-DialogBox-Header.png'), W / 2 - 128, -12, 256, 64)
    c.text('Interface', W / 2, 2, 12, GOLD, anchor='ma')
    c.text('Game', 40, 22, 10, WHITE)
    c.text('AddOns', 90, 22, 10, GOLD)
    c.border(22, 40, 175, 429, 'UI-Tooltip-Border.png', 16, bg=(10, 10, 10, 200))
    y = 50
    for name in CATEGORIES:
        if name == 'Centurion':
            c.blit(art('UI-MinusButton-Up.png'), 180, y - 1, 12, 12)
        c.text(name, 30, y, 10, GOLD)
        y += 15.3
    for sub in SUBPAGES:
        if sub == selected:
            c.rect(28, y - 2, 162, 14, (60, 60, 140, 160))
        c.text(sub, 38, y, 8, WHITE if sub == selected else GOLD)
        y += 15.3
    c.border(PX, PY, PW, PH, 'UI-Tooltip-Border.png', 16, bg=(10, 10, 10, 200))
    # anything drawn past the container's inner edge is the bug we are guarding against
    return PX, PY, PW


def overflow_guard(c):
    c.d.rectangle(((PX + PW) * S, PY * S, (PX + PW + 1) * S, (PY + PH) * S), fill=(255, 0, 0, 255))
    c.d.rectangle((PX * S, (PY + PH) * S, (PX + PW) * S, (PY + PH + 1) * S), fill=(255, 0, 0, 255))


def header(c, x0, y0, pw, title, sub):
    c.text(title, x0 + 16, y0 + 16, 16, GOLD)
    return y0 + 40 + c.wrap(sub, x0 + 16, y0 + 40, 10, WHITE, pw - 32) + 10


def section(c, x, y, title):
    c.text(title, x + 2, y, 12, GOLD)
    return y + 16


def editbox(c, x, y, label, value, w=80, note=None):
    lw = c.text(label, x + 4, y + 10, 12, WHITE, anchor='lm')
    bx = x + 4 + lw + 14
    c.rect(bx, y, w, 20, (0, 0, 0, 255))
    c.d.rectangle((bx * S, y * S, (bx + w) * S, (y + 20) * S), outline=(110, 110, 110, 255), width=S)
    c.text(value, bx + 6, y + 10, 12, WHITE, anchor='lm')
    if note:
        c.text(note, bx + w + 8, y + 10, 10, GREYT, anchor='lm')
    return y + 24


def dropdown(c, x, y, label, value, w=100):
    lw = c.text(label, x + 4, y + 10, 12, WHITE, anchor='lm')
    bx = x + 4 + lw + 12
    c.rect(bx, y - 1, w + 20, 22, (20, 20, 20, 255))
    c.d.rectangle((bx * S, (y - 1) * S, (bx + w + 20) * S, (y + 21) * S), outline=(140, 120, 60, 255), width=S)
    c.text(value, bx + w / 2 + 4, y + 10, 10, WHITE, anchor='mm')
    ax = bx + w + 4
    c.d.polygon([((ax) * S, (y + 7) * S), ((ax + 10) * S, (y + 7) * S), ((ax + 5) * S, (y + 14) * S)], fill=GOLD)
    return y + 26


def button(c, x, y, label, w=150):
    c.blit(art('UI-Panel-Button-Up.png'), x, y, w, 22, crop=(0.0, 0.0, 0.625, 0.6875))
    c.text(label, x + w / 2, y + 11, 12, GOLD, anchor='mm')


def note(c, x, y, s, width):
    return y + c.wrap(s, x + 4, y, 10, GREYT, width) + 6


def auction_page(c, x0, y0, pw):
    y = header(c, x0, y0, pw, 'Auction House',
               'Auto Auction sells what is in your bags at the auction house. Buyout, bid, '
               'undercut and rarities are on its panel there. Never sell an item: /aa skip <item link>.')
    x = x0 + 14
    for label, on, aside in (('Start selling when the auction house opens', False, None),
                             ('Show the Auto Auction panel there', True, None),
                             ('Only sell gear', True, '(things you can wear or wield)'),
                             ('Price every duration off the 12h deposit', False, None),
                             ('One chat line per listing', True, None)):
        y = checkbox(c, x, y, label, on, note=aside)
    y = dropdown(c, x, y + 6, 'Listings run for', '12 hours') + 2
    y = section(c, x, y, 'Prices')
    y = editbox(c, x + 8, y, 'Never list for less than', '1c', note='(e.g. 1g 50s)')
    y = editbox(c, x + 8, y, 'Smallest deposit to price from', '1s') + 4
    y = section(c, x, y, 'Undercutting')
    y = editbox(c, x + 8, y, 'Never undercut below', '1', w=40, note='x the deposit (0: none)') + 16
    slider(c, x + 6, y, 'Opening bid', '80%', '1%', '100%', w=170)
    slider(c, x + 6 + 195, y, 'Search pages per item', '3', '1', '10', w=170)


def pvp_page(c, x0, y0, pw):
    y = header(c, x0, y0, pw, 'PvP',
               'Diminishing returns icons on enemy frames. Changes apply at once. '
               'Where PvP frames sit is set in Edit Mode.')
    x = x0 + 14
    y = section(c, x, y, 'Diminishing returns')
    y = checkbox(c, x, y, 'Grey out the icon while a diminish runs', True) + 26
    slider(c, x + 6, y, 'Icon size', '24', '16', '48', w=170)
    slider(c, x + 6 + 195, y, 'Icon spacing', '2', '0', '10', w=170)


def interface_page(c, x0, y0, pw):
    y = header(c, x0, y0, pw, 'Interface',
               'Macro sets and the Centurion starting settings. Where frames sit is set in Edit Mode.')
    x = x0 + 14
    y = section(c, x, y, 'Macro sets')
    y = checkbox(c, x, y, 'Include account-wide macros in macro sets', False)
    y = note(c, x + 22, y + 2, '/classboot msave and /classboot mload save and load them.', pw - 70) + 8
    y = section(c, x, y, 'Centurion starting settings')
    y = note(c, x, y, 'What a new account starts with: auto loot, status text, camera zoomed out '
                      'further and never following, enemy nameplates on, all four extra action bars, '
                      'the equipment manager and talent previews.', pw - 40)
    button(c, x + 4, y + 2, 'Apply now', w=140)
    button(c, x + 4 + 150, y + 2, 'Apply at next login', w=150)
    note(c, x, y + 30, 'Your other settings are left as they are.', pw - 40)


def render(out, page):
    c = Canvas()
    x0, y0, pw = frame(c, page)
    {'Auction House': auction_page, 'PvP': pvp_page, 'Interface': interface_page}[page](c, x0, y0, pw)
    chrome_buttons(c)
    overflow_guard(c)
    c.im.convert('RGB').save(out)
    print('wrote', out)


if __name__ == '__main__':
    for page, fn in (('Auction House', 'centurion_auction_preview.png'), ('PvP', 'centurion_pvp_preview.png'),
                     ('Interface', 'centurion_interface_preview.png')):
        render(os.path.join(HERE, fn), page)
