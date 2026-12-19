#!/usr/bin/env python3
"""Preview the proposed Centurion option sub-pages (Auction House, PvP, Interface)
that hold the settings of the addons moved into FrameXML (2026-12-19).

Same frame and widgets as gamepad_render.py. Values shown are the modules' real
defaults (CENTURION_AutoAuction `defaults`, CENTURION_Diminish `defaults`, ...).
Dropdowns and edit boxes are drawn plainly (no art pulled for them yet).
"""
import os

from gamepad_render import (Canvas, art, checkbox, slider, chrome_buttons, font,
                            GOLD, WHITE, GREYT, W, H, S, HERE)

SUBPAGES = ['Gamepad', 'Gamepad Buttons', 'Auction House', 'PvP', 'Interface']


def frame(c, selected):
    bg = art('UI-DialogBox-Background.png')
    for yy in range(0, H, 64):
        for xx in range(0, W, 64):
            c.blit(bg, xx, yy, 64, 64)
    c.border(0, 0, W, H, 'UI-DialogBox-Border.png', 32)
    c.blit(art('UI-DialogBox-Header.png'), W / 2 - 128, -12, 256, 64)
    c.text('Interface Options', W / 2, 2, 12, GOLD, anchor='ma')
    c.text('Game', 40, 30, 12, WHITE)
    c.text('AddOns', 100, 30, 12, GOLD)
    c.border(22, 40, 175, 570, 'UI-Tooltip-Border.png', 16, bg=(10, 10, 10, 200))
    y = 50
    for name in ['Controls', 'Combat', 'Display', 'Objectives', 'Social', 'Action Bars',
                 'Names', 'Combat Text', 'Status Text', 'Party & Raid', 'Camera', 'Mouse',
                 'Help', 'Languages', 'Centurion']:
        if name == 'Centurion':
            c.blit(art('UI-MinusButton-Up.png'), 30, y - 1, 14, 14)
        c.text(name, 48, y, 12, GOLD)
        y += 18
    for sub in SUBPAGES:
        if sub == selected:
            c.rect(30, y - 2, 160, 16, (60, 60, 140, 160))
        c.text(sub, 60, y, 12, WHITE if sub == selected else GOLD)
        y += 18
    px, py, pw, ph = 213, 40, 623, 570
    c.border(px, py, pw, ph, 'UI-Tooltip-Border.png', 16, bg=(10, 10, 10, 200))
    return px, py, pw


def header(c, x0, y0, pw, title, sub):
    c.text(title, x0 + 16, y0 + 16, 16, GOLD)
    return y0 + 40 + c.wrap(sub, x0 + 16, y0 + 40, 10, WHITE, pw - 48) + 14


def section(c, x, y, title):
    c.text(title, x + 2, y, 12, GOLD)
    return y + 20


def editbox(c, x, y, label, value, w=90, note=None):
    """InputBoxTemplate-like: label left, box right of it."""
    lw = c.text(label, x + 4, y + 10, 12, WHITE, anchor='lm')
    bx = x + 4 + lw + 10
    c.rect(bx, y, w, 20, (0, 0, 0, 255))
    c.d.rectangle((bx * S, y * S, (bx + w) * S, (y + 20) * S), outline=(110, 110, 110, 255), width=S)
    c.text(value, bx + 6, y + 10, 12, WHITE, anchor='lm')
    if note:
        c.text(note, bx + w + 8, y + 10, 10, GREYT, anchor='lm')
    return y + 26


def dropdown(c, x, y, label, value, w=120):
    lw = c.text(label, x + 4, y + 10, 12, WHITE, anchor='lm')
    bx = x + 4 + lw + 10
    c.rect(bx, y - 1, w, 22, (20, 20, 20, 255))
    c.d.rectangle((bx * S, (y - 1) * S, (bx + w) * S, (y + 21) * S), outline=(140, 120, 60, 255), width=S)
    c.text(value, bx + 8, y + 10, 12, WHITE, anchor='lm')
    ax = bx + w - 18
    c.d.polygon([((ax) * S, (y + 7) * S), ((ax + 10) * S, (y + 7) * S), ((ax + 5) * S, (y + 14) * S)], fill=GOLD)
    return y + 28


def button(c, x, y, label, w=150):
    c.blit(art('UI-Panel-Button-Up.png'), x, y, w, 22, crop=(0.0, 0.0, 0.625, 0.6875))
    c.text(label, x + w / 2, y + 11, 12, GOLD, anchor='mm')


def note(c, x, y, s, width=560):
    return y + c.wrap(s, x + 4, y, 10, GREYT, width) + 8


def auction_page(c, x0, y0, pw):
    y = header(c, x0, y0, pw, 'Auction House',
               'Auto Auction lists what is in your bags when you are at the auction house. '
               'The buyout, opening bid, undercut switch and rarities stay on its panel there; '
               'everything else is here. Changes apply at once.')
    x = x0 + 14
    y = checkbox(c, x, y, 'Start selling as soon as the auction house opens', False) + 4
    y = checkbox(c, x, y, 'Show the Auto Auction panel at the auction house', True) + 4
    y = checkbox(c, x, y, 'Only sell gear', True, note='(things you can wear or wield)') + 4
    y = checkbox(c, x, y, 'Price every duration off the 12 hour deposit', False) + 4
    y = checkbox(c, x, y, 'One chat line per listing', True) + 10
    y = dropdown(c, x, y, 'Listings run for', '12 hours') + 6

    y = section(c, x, y, 'Prices')
    y = editbox(c, x + 8, y, 'Never list for less than', '1c', note='(e.g. 1g 50s)')
    y = editbox(c, x + 8, y, 'Smallest deposit to price from', '1s') + 8

    y = section(c, x, y, 'Undercutting (when it is switched on at the auction house)')
    y = editbox(c, x + 8, y, 'Undercut the cheapest listing by', '1c', w=70, note='per item')
    y = editbox(c, x + 8, y, 'Never undercut below', '1', w=50, note='x the deposit') + 26
    slider(c, x + 18, y, 'Opening bid', '80% of the buyout', '1%', '100%', w=200)
    slider(c, x + 18 + 240, y, 'Search pages read per item', '3', '1', '10', w=200)
    y += 50
    note(c, x, y, 'Items you never want sold: /aa skip <item link>, /aa skiplist.')


def pvp_page(c, x0, y0, pw):
    y = header(c, x0, y0, pw, 'PvP',
               'Diminishing returns icons on enemy frames. Changes apply at once. Where PvP '
               'frames sit is set in Edit Mode.')
    x = x0 + 14
    y = section(c, x, y, 'Diminishing returns')
    y = checkbox(c, x, y, 'Grey out the icon while a diminish is running', True) + 30
    slider(c, x + 18, y, 'Icon size', '24', '16', '48', w=200)
    slider(c, x + 18 + 240, y, 'Icon spacing', '2', '0', '10', w=200)


def interface_page(c, x0, y0, pw):
    y = header(c, x0, y0, pw, 'Interface',
               'Macro sets and the Centurion starting settings. Where frames sit is set in Edit Mode.')
    x = x0 + 14
    y = section(c, x, y, 'Macro sets')
    y = checkbox(c, x, y, 'Include account-wide macros when saving a macro set', False) + 2
    y = note(c, x + 22, y + 2, 'Macro sets are saved and loaded with /classboot msave and /classboot mload.') + 8
    y = section(c, x, y, 'Centurion starting settings')
    y = note(c, x, y, 'What a new account starts with: auto loot, status text, camera zoomed out '
                      'further and never following, enemy nameplates on, all four extra action bars, '
                      'the equipment manager and talent previews.')
    button(c, x + 4, y + 2, 'Apply now')
    button(c, x + 4 + 160, y + 2, 'Apply at next login', w=170)
    c.text('Your other settings are left as they are.', x + 4 + 340, y + 13, 10, GREYT, anchor='lm')


def render(out, page):
    c = Canvas()
    x0, y0, pw = frame(c, page)
    {'Auction House': auction_page, 'PvP': pvp_page, 'Interface': interface_page}[page](c, x0, y0, pw)
    chrome_buttons(c)
    c.im.convert('RGB').save(out)
    print('wrote', out)


if __name__ == '__main__':
    for page, fn in (('Auction House', 'centurion_auction_preview.png'), ('PvP', 'centurion_pvp_preview.png'),
                     ('Interface', 'centurion_interface_preview.png')):
        render(os.path.join(HERE, fn), page)
