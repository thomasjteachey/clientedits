#!/usr/bin/env python3
"""Render the Gamepad options page (framexml/CenturionGamePad.lua) inside the
3.3.5 Interface Options frame, from the client's own art and fonts.

Geometry: InterfaceOptionsFrame.xml (858x660, category list 175 wide at 22,-40,
panel container to its right) and the anchors in CenturionGamePad.lua. Template
sizes: InterfaceOptionsCheckButtonTemplate 26x26 with its label 2 to the right;
OptionsSliderTemplate 17 tall, label above, Low/High below. y grows downward.
"""
import os
import sys
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ART = os.path.join(HERE, 'art')
FONT = os.path.join(HERE, 'FRIZQT__.TTF')
S = 2
W, H = 858, 660
GOLD = (255, 209, 0)
WHITE = (255, 255, 255)
GREYT = (128, 128, 128)


def art(n):
    return Image.open(os.path.join(ART, n)).convert('RGBA')


def font(h):
    return ImageFont.truetype(FONT, int(round(h * S)))


class Canvas:
    def __init__(self):
        self.im = Image.new('RGBA', (W * S, H * S), (0, 0, 0, 255))
        self.d = ImageDraw.Draw(self.im)

    def blit(self, image, x, y, w, h, crop=None):
        if crop:
            l, t, r, b = crop
            image = image.crop((int(l * image.width), int(t * image.height),
                                int(r * image.width), int(b * image.height)))
        image = image.resize((max(1, int(w * S)), max(1, int(h * S))), Image.LANCZOS)
        self.im.alpha_composite(image, (int(x * S), int(y * S)))

    def rect(self, x, y, w, h, fill):
        self.d.rectangle((x * S, y * S, (x + w) * S, (y + h) * S), fill=fill)

    def text(self, s, x, y, h, colour, anchor='la'):
        f = font(h)
        self.d.text((x * S + 1, y * S + 1), s, font=f, fill=(0, 0, 0, 255), anchor=anchor)
        self.d.text((x * S, y * S), s, font=f, fill=colour, anchor=anchor)
        return self.d.textlength(s, font=f) / S

    def wrap(self, s, x, y, h, colour, width, spacing=2):
        f = font(h)
        lines, cur = [], ''
        for word in s.split(' '):
            t = (cur + ' ' + word).strip()
            if self.d.textlength(t, font=f) / S > width and cur:
                lines.append(cur)
                cur = word
            else:
                cur = t
        lines.append(cur)
        for i, line in enumerate(lines):
            self.text(line, x, y + i * (h + spacing), h, colour)
        return len(lines) * (h + spacing) - spacing

    def border(self, x, y, w, h, tex, edge, bg=None):
        """A Backdrop edge file: 8 slices side by side (L R T B TL TR BL BR)."""
        if bg:
            self.rect(x + 4, y + 4, w - 8, h - 8, bg)
        e = art(tex)
        sl = lambda i: (i / 8, 0, (i + 1) / 8, 1)
        for yy in range(int(y + edge), int(y + h - edge), edge):
            hh = min(edge, y + h - edge - yy)
            self.blit(e, x, yy, edge, hh, crop=(0 / 8, 0, 1 / 8, hh / edge))
            self.blit(e, x + w - edge, yy, edge, hh, crop=(1 / 8, 0, 2 / 8, hh / edge))
        for xx in range(int(x + edge), int(x + w - edge), edge):
            ww = min(edge, x + w - edge - xx)
            top = e.crop((2 * e.width // 8, 0, 3 * e.width // 8, e.height)).rotate(90, expand=True)
            bot = e.crop((3 * e.width // 8, 0, 4 * e.width // 8, e.height)).rotate(90, expand=True)
            self.blit(top, xx, y, ww, edge, crop=(0, 0, ww / edge, 1))
            self.blit(bot, xx, y + h - edge, ww, edge, crop=(0, 0, ww / edge, 1))
        self.blit(e, x, y, edge, edge, crop=sl(4))
        self.blit(e, x + w - edge, y, edge, edge, crop=sl(5))
        self.blit(e, x, y + h - edge, edge, edge, crop=sl(6))
        self.blit(e, x + w - edge, y + h - edge, edge, edge, crop=sl(7))


def checkbox(c, x, y, label, checked, enabled=True, note=None):
    c.blit(art('UI-CheckBox-Up.png'), x, y, 26, 26)
    if checked:
        c.blit(art('UI-CheckBox-Check.png' if enabled else 'UI-CheckBox-Check-Disabled.png'), x, y, 26, 26)
    w = c.text(label, x + 26 + 0, y + 13, 12, WHITE if enabled else GREYT, anchor='lm')
    if note:
        c.text(note, x + 26 + w + 8, y + 13, 10, GREYT, anchor='lm')
    return y + 26


def slider(c, x, y, label, value, lo, hi, enabled=True, w=180):
    gold = GOLD if enabled else GREYT
    lw = c.d.textlength(label + ': ', font=font(10)) / S
    vw = c.d.textlength(value, font=font(10)) / S
    # centred as one string: label gold, value white
    start = x + w / 2 - (lw + vw) / 2
    c.text(label + ': ', start, y, 10, gold, anchor='ls')
    c.text(value, start + lw, y, 10, WHITE if enabled else GREYT, anchor='ls')
    c.border(x, y + 2, w, 17, 'UI-SliderBar-Border.png', 8, bg=(20, 20, 20, 255))
    frac = 0.35 if not enabled else 0.35
    c.blit(art('UI-SliderBar-Button-Horizontal.png'), x + 4 + frac * (w - 40), y + 2 - 7, 32, 32)
    c.text(lo, x + 2, y + 22, 10, WHITE if enabled else GREYT, anchor='la')
    c.text(hi, x + w - 2, y + 22, 10, WHITE if enabled else GREYT, anchor='ra')


def render(out, page='gamepad', tab=0):
    c = Canvas()
    # dialog background + border
    bg = art('UI-DialogBox-Background.png')
    for yy in range(0, H, 64):
        for xx in range(0, W, 64):
            c.blit(bg, xx, yy, 64, 64)
    c.border(0, 0, W, H, 'UI-DialogBox-Border.png', 32)
    c.blit(art('UI-DialogBox-Header.png'), W / 2 - 128, -12, 256, 64)
    c.text('Interface Options', W / 2, 2, 12, GOLD, anchor='ma')

    # tabs (drawn plainly)
    c.text('Game', 40, 30, 12, WHITE)
    c.text('AddOns', 100, 30, 12, GOLD)

    # category list
    c.border(22, 40, 175, 570, 'UI-Tooltip-Border.png', 16, bg=(10, 10, 10, 200))
    cats = ['Controls', 'Combat', 'Display', 'Objectives', 'Social', 'Action Bars',
            'Names', 'Combat Text', 'Status Text', 'Party & Raid', 'Camera', 'Mouse',
            'Help', 'Languages', 'Centurion']
    y = 50
    for name in cats:
        if name == 'Centurion':
            c.blit(art('UI-MinusButton-Up.png'), 30, y - 1, 14, 14)
        c.text(name, 48, y, 12, GOLD)
        y += 18
    for sub in ('Gamepad', 'Gamepad Buttons'):
        selected = (sub == 'Gamepad') == (page == 'gamepad')
        if selected:
            c.rect(30, y - 2, 160, 16, (60, 60, 140, 160))
        c.text(sub, 60, y, 12, WHITE if selected else GOLD)
        y += 18

    # panel container
    px, py, pw, ph = 213, 40, 623, 570
    c.border(px, py, pw, ph, 'UI-Tooltip-Border.png', 16, bg=(10, 10, 10, 200))
    x0, y0 = px, py
    if page == 'buttons':
        buttons_page(c, x0, y0, pw, tab)
    else:
        gamepad_page(c, x0, y0, pw)
    chrome_buttons(c)
    c.im.convert('RGB').save(out)
    print('wrote', out)


def gamepad_page(c, x0, y0, pw):
    c.text('Gamepad', x0 + 16, y0 + 16, 16, GOLD)
    sub = ('Play with an Xbox controller (PlayStation controllers through Steam Input '
           'or DS4Windows). Changes apply at once.')
    sh = c.wrap(sub, x0 + 16, y0 + 40, 10, WHITE, pw - 48)
    y = y0 + 40 + sh + 14
    x = x0 + 14
    y = checkbox(c, x, y, 'Enable gamepad', True) + 4
    y = checkbox(c, x, y, 'Turn and run toward the stick direction', True,
                 note='(off: back-pedal and strafe)') + 4
    y = checkbox(c, x + 16, y, 'Character turns with the camera while moving', True, enabled=False) + 4
    y = checkbox(c, x, y, 'Invert camera up and down', False) + 4
    y = checkbox(c, x, y, 'Show the controller action bars', True) + 14

    c.text('Sticks', x + 2, y, 12, GOLD)
    hy = y + 12
    sx, sy = x + 2 + 8, hy + 24
    slider(c, sx, sy, 'Camera speed', '1.00', '0.20', '4.00')
    slider(c, sx, sy + 55, 'Turn speed', '14', '2', '40')
    slider(c, sx, sy + 110, 'Cursor speed', '1.20', '0.20', '4.00')
    slider(c, x + 2 + 228, sy, 'Left stick dead zone', '0.24', '0.05', '0.60')
    slider(c, x + 2 + 228, sy + 55, 'Right stick dead zone', '0.20', '0.05', '0.60')
    slider(c, x + 2 + 228, sy + 110, 'Action bar size', '1.00', '0.50', '1.50')

    by = sy + 110 + 17 + 28
    c.text('Buttons', sx - 8, by, 12, GOLD)
    lines = [
        [('Change what each controller button does on the ', 0), ('Gamepad Buttons', 1),
         (' page, next to this one.', 0)],
        [('In cursor mode the right stick moves the pointer, ', 0), ('A', 1), (' clicks and ', 0),
         ('B', 1), (' right-clicks.', 0)],
    ]
    ly = by + 12 + 8
    for parts in lines:
        lx = sx - 8
        for t, hi in parts:
            lx += c.text(t, lx, ly, 10, GOLD if hi else WHITE)
        ly += 13


def chrome_buttons(c):
    # Okay / Cancel / Defaults (stock buttons)
    btn = art('UI-Panel-Button-Up.png')
    for bx, bw, label in ((W - 22 - 96 - 96 - 4, 96, 'Okay'), (W - 22 - 96, 96, 'Cancel'), (22, 96, 'Defaults')):
        c.blit(btn, bx, H - 38, bw, 22, crop=(0.0, 0.0, 0.625, 0.6875))
        c.text(label, bx + bw / 2, H - 27, 12, GOLD, anchor='mm')


NAMES = {
    'JUMP': 'Jump', 'TOGGLEAUTORUN': 'Toggle Autorun', 'INTERACTTARGET': 'Interact With Target',
    'TARGETNEARESTENEMY': 'Target Nearest Enemy', 'TARGETPREVIOUSENEMY': 'Target Previous Enemy',
    'TARGETNEARESTFRIEND': 'Target Nearest Friend', 'TARGETSELF': 'Target Self',
    'ASSISTTARGET': 'Assist Target', 'TOGGLEGAMEMENU': 'Toggle Game Menu',
    'TOGGLEWORLDMAP': 'Toggle World Map', 'OPENALLBAGS': 'Open All Bags',
    'TOGGLESPELLBOOK': 'Toggle Spellbook', 'TOGGLECHARACTER0': 'Toggle Character Pane',
    'CURSOR': 'Cursor mode (on / off)',
}


def name_of(cmd):
    if not cmd:
        return None
    if cmd in NAMES:
        return NAMES[cmd]
    for pre, label in (('MULTIACTIONBAR1BUTTON', 'BottomLeft Action Button '),
                       ('MULTIACTIONBAR3BUTTON', 'Right Action Button '),
                       ('MULTIACTIONBAR2BUTTON', 'BottomRight Action Button '),
                       ('ACTIONBUTTON', 'Action Button ')):
        if cmd.startswith(pre):
            return label + cmd[len(pre):]
    return cmd


def buttons_page(c, x0, y0, pw, tab=0):
    import re
    src = open(os.path.join(HERE, '..', '..', '..', 'src', 'gamepad.cpp'), encoding='utf-8').read()
    defaults = dict(re.findall(r'\{ "([A-Z+]+)",\s+"([A-Z0-9_]+)" \}', src))
    c.text('Gamepad Buttons', x0 + 16, y0 + 16, 16, GOLD)
    sub = ('Pick a tab, then click a slot to choose what that button does: on its own, '
           'or while you hold LT, RT or both on the controller.')
    sh = c.wrap(sub, x0 + 16, y0 + 40, 10, WHITE, pw - 48)
    top = y0 + 40 + sh + 14
    # OptionsFrameTabButtonTemplate: 24 tall, text + padding wide, overlapping by 16
    tx = x0 + 16
    active, inactive = art('UI-OptionsFrame-ActiveTab.png'), art('UI-OptionsFrame-InActiveTab.png')
    for k, label in enumerate(('Press', 'Hold LT', 'Hold RT', 'Hold LT + RT')):
        tw = c.d.textlength(label, font=font(10)) / S + 40
        c.blit(active if k == tab else inactive, tx, top - (3 if k == tab else 0), tw, 27 if k == tab else 24)
        c.text(label, tx + tw / 2, top + 14, 10, WHITE if k == tab else GOLD, anchor='mm')
        tx += tw - 16
    c.rect(x0 + 16, top + 23, pw - 32, 1, (255, 255, 255, 60))
    rows = [('A', 'A'), ('B', 'B'), ('X', 'X'), ('Y', 'Y'), ('LB', 'LB'), ('RB', 'RB'),
            ('DPADUP', 'D-pad up'), ('DPADDOWN', 'D-pad down'), ('DPADLEFT', 'D-pad left'),
            ('DPADRIGHT', 'D-pad right'), ('LS', 'L3 (press left stick)'),
            ('RS', 'R3 (press right stick)'), ('START', 'Start'), ('BACK', 'Back')]
    pre = ('', 'LT+', 'RT+', 'LT+RT+')[tab]
    btn = art('UI-Panel-Button-Up.png')
    for r, (key, label) in enumerate(rows):
        cy = top + 24 + 14 + r * 26 + 6
        c.text(label, x0 + 16 + 8, cy, 12, WHITE, anchor='lm')
        bx = x0 + 16 + 8 + 190
        c.blit(btn, bx, cy - 11, 280, 22, crop=(0.0, 0.0, 0.625, 0.6875))
        n = name_of(defaults.get(pre + key))
        c.text(n or 'None', bx + 140, cy, 10, WHITE if n else GREYT, anchor='mm')
    c.blit(btn, x0 + 16, y0 + 570 - 16 - 22, 150, 22, crop=(0.0, 0.0, 0.625, 0.6875))
    c.text('Reset to defaults', x0 + 16 + 75, y0 + 570 - 16 - 11, 12, GOLD, anchor='mm')
    c.text('Changes apply at once.', x0 + 16 + 150 + 12, y0 + 570 - 16 - 11, 10, GREYT, anchor='lm')


if __name__ == '__main__':
    render(os.path.join(HERE, 'gamepad_preview.png'))
    render(os.path.join(HERE, 'gamepad_buttons_preview.png'), page='buttons')
    render(os.path.join(HERE, 'gamepad_buttons_lt_preview.png'), page='buttons', tab=1)
