#!/usr/bin/env python3
"""Render the controller action bars (framexml/CenturionGamePadHUD.lua) on a
1365x768 UIParent (a 16:9 screen), from the client's own art.

Geometry is CenturionGamePadHUD.lua's: the HUD is 800x300 at BOTTOM 0,58;
cluster centres at LAYERS[id].x / .y from its bottom centre; slots at
SLOTS[i].x / .y from the cluster centre (y up); the active cluster scaled
1.08 about its centre, the others at alpha 0.8 (no layer held) or 0.45.
The mapping is gamepad.cpp's kDefaults, with stand-in spell icons on the
action buttons. y grows downward here.
"""
import math
import os
import re
from PIL import Image, ImageDraw, ImageFont, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
ART = os.path.join(HERE, 'art', 'hud')
FRIZ = os.path.join(HERE, 'FRIZQT__.TTF')
ARIALN = os.path.join(HERE, 'ARIALN.TTF')
S = 1.5
W, H = 1365, 768

SIZE, SHOULDER = 34, 24
DX, DY, HALF = 38, 21, 66
LAYERS = {0: ('', 0, 215, None), 1: ('LT+', -275, 130, 'LT'),
          2: ('RT+', 275, 130, 'RT'), 3: ('LT+RT+', 0, 45, 'LT + RT')}
SLOTS = [('DPADUP', -HALF, DY, False, False), ('DPADLEFT', -HALF - DX, 0, False, False),
         ('DPADRIGHT', -HALF + DX, 0, False, False), ('DPADDOWN', -HALF, -DY, False, False),
         ('Y', HALF, DY, True, False), ('X', HALF - DX, 0, True, False),
         ('B', HALF + DX, 0, True, False), ('A', HALF, -DY, True, False),
         ('LB', -HALF - DX, 38, False, True), ('RB', HALF + DX, 38, True, True)]

COMMAND_ICONS = {
    'JUMP': 'Spell_Magic_FeatherFall', 'TOGGLEAUTORUN': 'Ability_Rogue_Sprint',
    'TARGETNEARESTENEMY': 'Ability_Hunter_MarkedForDeath', 'TARGETPREVIOUSENEMY': 'Ability_Hunter_MarkedForDeath',
    'TARGETNEARESTFRIEND': 'Spell_Holy_FlashHeal', 'TARGETSELF': 'Spell_Holy_InnerFire',
    'ASSISTTARGET': 'Ability_Warrior_BattleShout', 'INTERACTTARGET': 'INV_Gauntlets_04',
    'TOGGLEGAMEMENU': 'INV_Misc_Gear_01', 'TOGGLEWORLDMAP': 'INV_Misc_Map_01',
    'OPENALLBAGS': 'INV_Misc_Bag_08', 'TOGGLESPELLBOOK': 'INV_Misc_Book_09',
    'CURSOR': 'Point', 'TOGGLECHARACTER0': 'TempPortrait',
    'NEXTACTIONPAGE': 'UI-SpellbookIcon-NextPage-Up', 'PREVIOUSACTIONPAGE': 'UI-SpellbookIcon-PrevPage-Up',
}
# stand-in spells on the action buttons (a paladin's)
SPELLS = ['Spell_Holy_HolyBolt', 'Spell_Holy_FlashHeal', 'Spell_Holy_SealOfMight', 'Spell_Holy_Renew',
          'Ability_Paladin_HammeroftheRighteous', 'Spell_Holy_SearingLight', 'Spell_Holy_PowerWordShield',
          'Spell_Holy_Excorcism_02', 'Spell_Holy_Crusade', 'Spell_Holy_SealOfWrath', 'Spell_Holy_HolyNova',
          'Spell_Holy_PrayerOfHealing02', 'Spell_Holy_GreaterHeal', 'Ability_ThunderBolt',
          'Spell_Holy_SealOfRighteousness', 'Spell_Holy_DivineSpirit', 'Spell_Holy_SealOfSacrifice',
          'Spell_Holy_LayOnHands', 'Spell_Holy_Heal', 'Spell_Holy_HealingAura']


def art(n):
    return Image.open(os.path.join(ART, n + '.png')).convert('RGBA')


def defaults():
    src = open(os.path.join(HERE, '..', '..', '..', 'src', 'gamepad.cpp'), encoding='utf-8').read()
    return dict(re.findall(r'\{ "([A-Z+]+)",\s+"([A-Z0-9_]+)" \}', src))


class Canvas:
    def __init__(self):
        self.im = Image.new('RGBA', (int(W * S), int(H * S)))
        d = ImageDraw.Draw(self.im)
        for y in range(int(H * S)):      # a dusk-ish stand-in for the world
            t = y / (H * S)
            d.line([(0, y), (W * S, y)], fill=(int(70 + 40 * t), int(80 + 20 * t), int(95 - 35 * t), 255))
        self.d = ImageDraw.Draw(self.im)

    def paste(self, image, cx, cy, w, h, alpha=1.0):
        image = image.resize((max(1, int(w * S)), max(1, int(h * S))), Image.LANCZOS)
        if alpha < 1:
            a = image.split()[3].point(lambda v: int(v * alpha))
            image.putalpha(a)
        self.im.alpha_composite(image, (int((cx - w / 2) * S), int((cy - h / 2) * S)))

    def text(self, s, x, y, size, colour, f=FRIZ, anchor='mm', outline=False):
        font = ImageFont.truetype(f, int(size * S))
        if outline:
            for ox in (-1, 0, 1):
                for oy in (-1, 0, 1):
                    self.d.text((x * S + ox, y * S + oy), s, font=font, fill=(0, 0, 0, 255), anchor=anchor)
        else:
            self.d.text((x * S + 1, y * S + 1), s, font=font, fill=(0, 0, 0, 255), anchor=anchor)
        self.d.text((x * S, y * S), s, font=font, fill=colour, anchor=anchor)
        return self.d.textlength(s, font=font) / S


def circle(image):
    m = Image.new('L', image.size, 0)
    ImageDraw.Draw(m).ellipse((0, 0, image.width - 1, image.height - 1), fill=255)
    m = m.filter(ImageFilter.GaussianBlur(0.6))
    out = image.copy()
    out.putalpha(Image.composite(image.split()[3], Image.new('L', image.size, 0), m))
    return out


def tint(image, rgb):
    r, g, b, a = image.split()
    r = r.point(lambda v: int(v * rgb[0]))
    g = g.point(lambda v: int(v * rgb[1]))
    b = b.point(lambda v: int(v * rgb[2]))
    return Image.merge('RGBA', (r, g, b, a))


def cooldown(image, frac):
    """The sweep: a dark pie over the part still cooling down."""
    over = Image.new('RGBA', image.size, (0, 0, 0, 0))
    ImageDraw.Draw(over).pieslice((-image.width, -image.height, 2 * image.width, 2 * image.height),
                                  -90, -90 + 360 * frac, fill=(0, 0, 0, 170))
    out = image.copy()
    out.alpha_composite(over)
    return out


def slot(c, cx, cy, size, rnd, icon, alpha, state=None, count=None):
    # background
    if rnd:
        bg = circle(Image.new('RGBA', (64, 64), (0, 0, 0, 153)))
        c.paste(bg, cx, cy, size, size, alpha)
    else:
        bg = art('UI-Quickslot').crop((12, 12, 51, 51))
        c.paste(bg, cx, cy, size, size, alpha * 0.7)
    if icon:
        im = art(icon)
        if not rnd:
            w, h = im.size
            im = im.crop((int(0.07 * w), int(0.07 * h), int(0.93 * w), int(0.93 * h)))
        else:
            im = circle(im.resize((128, 128), Image.LANCZOS))
        if state == 'range':
            im = tint(im, (0.8, 0.1, 0.1))
        elif state == 'mana':
            im = tint(im, (0.5, 0.5, 1.0))
        if state == 'cooldown':
            im = cooldown(im, 0.62)
        c.paste(im, cx, cy, size, size, alpha)
    # border
    if rnd:
        ring = art('MiniMap-TrackingBorder').crop((2, 2, 37, 37))
        c.paste(ring, cx, cy, size * 35 / 25, size * 35 / 25, alpha)
    else:
        c.paste(art('UI-Quickslot2'), cx, cy, size * 66 / 36, size * 66 / 36, alpha)
    if count:
        c.text(count, cx + size / 2 - (2 if rnd else 0), cy + size / 2 - 2, 11 * size / 34,
               (255, 255, 255, int(255 * alpha)), f=ARIALN, anchor='rs', outline=True)


def badge(c, cx, cy, label, alpha):
    font = ImageFont.truetype(FRIZ, int(10 * S))
    tw = c.d.textlength(label, font=font) / S
    w, h = tw + 14, 18
    box = Image.new('RGBA', (int(w * S), int(h * S)), (0, 0, 0, 0))
    bd = ImageDraw.Draw(box)
    bd.rounded_rectangle((0, 0, box.width - 1, box.height - 1), radius=int(4 * S),
                         fill=(0, 0, 0, 204), outline=(153, 153, 153, 255), width=max(1, int(S)))
    c.paste(box, cx, cy, w, h, alpha)
    c.text(label, cx, cy, 10, (255, 255, 255, int(255 * alpha)))


def render(out, layer=0):
    c = Canvas()
    binds = defaults()
    spell_of, k = {}, 0
    # the stock main bar under the HUD, as a plain stand-in
    bar = Image.new('RGBA', (1024, 53), (25, 22, 18, 235))
    c.paste(bar, W / 2, H - 53 / 2, 1024, 53)
    c.text('(the main action bar, unchanged)', W / 2, H - 27, 11, (200, 190, 160, 255))

    hx, hy = W / 2, H - 58                  # the HUD's bottom centre
    samples = {'LT+B': 'range', 'RT+Y': 'mana'}     # out of range, not enough mana
    for lid in (3, 1, 2, 0):
        prefix, ox, oy, label = LAYERS[lid]
        active = lid == layer
        scale = 1.08 if active else 1.0
        alpha = 1.0 if active else (0.8 if layer == 0 else 0.45)
        ccx, ccy = hx + ox, hy - oy
        for name, sx, sy, rnd, small in SLOTS:
            key = prefix + name
            cmd = binds.get(key, '')
            size = (SHOULDER if small else SIZE) * scale
            icon = None
            if cmd.startswith('ACTIONBUTTON') or cmd.startswith('MULTIACTIONBAR'):
                if cmd not in spell_of:
                    spell_of[cmd] = SPELLS[k % len(SPELLS)]
                    k += 1
                icon = spell_of[cmd]
            elif cmd:
                icon = COMMAND_ICONS.get(cmd, 'INV_Misc_QuestionMark')
            count = '3' if key == 'RT+A' else None
            slot(c, ccx + sx * scale, ccy - sy * scale, size, rnd, icon, alpha, samples.get(key), count)
        if label:
            badge(c, ccx, ccy + (DY + 12) * scale, label, alpha)
    c.im.convert('RGB').save(out)
    print('wrote', out)


if __name__ == '__main__':
    render(os.path.join(HERE, 'gamepad_hud_preview.png'))
    render(os.path.join(HERE, 'gamepad_hud_lt_preview.png'), layer=1)
    render(os.path.join(HERE, 'gamepad_hud_ltrt_preview.png'), layer=3)
