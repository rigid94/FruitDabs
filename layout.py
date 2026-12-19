#!/usr/bin/env python3
"""FruitDabs: control a Puffco Peak Pro from GTA VI's phone (FruitBasket app).
Tabs: Home, Profiles, Lights, Stats. Pages app.c opens: 4 "Puffcos in range" (a list), 5 the profile editor, 6 the
colour wheel (a profile's light, or the lantern's), 7 a text test (which of the game's fonts draw emoji).

Home is a live page (Makefile: PHONE_LIVE_PAGE=0): its picture (PIC_HERO, slot 0) is what hero.c draws, many times a
second: the device with its lights in the profile's colour, the radar, the heat screen. hero.png is what it shows
until the first frame. The numbers are labels over it, so they stay sharp.

The 10 texts and 7 ints are few, so each page has them while it is on screen: app.c writes a page's own when it comes
up (PHONE_EV_PAGE) and whenever they change. INT(1) is always 100 (the meters' max), INT(2) and INT(6) 1 while
connected (two copies: a value may have at most 32 bindings on the screen).
  Home     TEXT(0) the big number over the hero "412°"  TEXT(9) under it "0:42 LEFT"  TEXT(2) the Puffco's name,
           without its emoji: those are a picture beside it (PIC_ART3), their number in the list's row 7, its value
           TEXT(5) its state, in the pill "READY"  TEXT(8) the profile's card "Cloud~n~485°F | 0:45"
           TEXT(6) battery "81%"  TEXT(1) under it "Charging"  TEXT(7) the bowl "74°F"  TEXT(4) under it "Safe to touch"
           the word there for a moment, "Cheers!": the list's row 4, its title; its value: 1 while the backdrop shows
           (PIC_ART0..1 side by side, behind the hero)
           the status, on one or two lines: the list's row 7, its title (TEXT(3) is the host's)
           INT(0) battery percent  INT(4) the bowl's heat 0..100
           INT(5) the profile in use + 1 (0: none): which colour dot the card shows
  Profiles list rows 0..3 (phone_list_row): "Cloud" and "485°F | 0:45 | in use"; the dots are PIC_DOT0..3
  Lights   TEXT(6) the lantern's colour  TEXT(7) its mood "Sunset"  TEXT(8) its tempo "40"  TEXT(1) brightness "80%"
           TEXT(5) what the last press did  INT(0) bit 0 the lantern is on, bit 1 stealth
  Stats    TEXT(0) lifetime dabs  TEXT(9) a day  TEXT(6) today  TEXT(7) streak  TEXT(1) best streak  TEXT(4) this
           session's  TEXT(8) "AR~n~3D" firmware and chamber  TEXT(5) "°F"  TEXT(2) the shortcuts "Off"
           INT(0) 1 while the shortcuts are on: the row shows the buttons' shapes
           the chart: PIC_ART0..1 side by side; PIC_ART2 the shortcut buttons' shapes;
# on Home PIC_ART3 the emoji of the Puffco's name; in the chooser a row's emoji (PIC_DOT0..3, then PIC_ART0..2)
  Editor   TEXT(0) "2: Cloud"  TEXT(1) "485°F"  TEXT(4) "0:45"  TEXT(6) the colour  TEXT(7) the mood "Breathe"
           TEXT(8) the tempo "40"
           TEXT(5) "Not saved yet"  INT(5) the profile + 1 (its dot)
  Colour   TEXT(1) what is being coloured  TEXT(6) hue "280°"  TEXT(7) saturation  TEXT(5) brightness  TEXT(0) the
           preset's name; the wheel: PIC_ART0..3, four quarters
The game neither cuts nor wraps a text: app.c cuts every value that can be long to what its place leaves it.
"""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
# FruitBasket's layout tools: from the clone the Makefile names (FRUITBASKET), by default next to this folder
sys.path.insert(0, os.path.join(os.environ.get('FRUITBASKET') or os.path.join(HERE, '..', 'FruitBasket'), 'sdk', 'layout'))
from phonekit import App, look
from phonekit.look import pt
from phonekit.ui import *
from phonekit.game import drop, named, set_bool
from PIL import Image, ImageDraw

TITLES = {0: 'FruitDabs', 1: 'Profiles', 2: 'Lights', 3: 'Stats', 4: 'Puffcos in Range', 5: 'Edit Profile', 6: 'Color'}
TAB_ICONS = [('Home', 'home'), ('Profiles', 'sparkle'), ('Lights', 'sun'), ('Stats', 'bars')]
ON, ON2, OFF = (INT(2), 1), (INT(6), 1), (INT(2), 0)
GREEN = 'COLOR_VALUE_POSITIVE'
ROW_WORD = 4                   # app.c: the row with the word over Home's picture (title) and what shows (value): 1 the backdrop + 2 the hero
ROW_STATUS = 7                 # app.c: the list's row that carries Home's status

_icon = look.icon
def icon(kind):
    """look's tab icons, and two of our own: a sun (Lights) and bars (Stats)."""
    if kind not in ('sun', 'bars'): return _icon(kind)
    import math
    S = 512; im = Image.new('RGBA', (S, S), (0, 0, 0, 0)); d = ImageDraw.Draw(im); w = (255, 255, 255, 255)
    if kind == 'sun':
        d.ellipse((176, 176, 336, 336), outline=w, width=34)
        for i in range(8):
            a = i * math.pi / 4; c, s = math.cos(a), math.sin(a)
            d.line([(256 + 130 * c, 256 + 130 * s), (256 + 196 * c, 256 + 196 * s)], fill=w, width=34)
    else:
        for i, h in enumerate((150, 250, 200, 340)):
            x = 84 + i * 94; d.rounded_rectangle((x, 436 - h, x + 62, 436), 16, fill=w)
    return im
look.icon = icon

# The home icon (our own drawing): the phone's tile, and what the game puts on the app's toasts. glyph: until it loads.
ICON = os.path.join(HERE, 'icon.png')   # tools/make_icon.py draws it
app = App(name='FruitDabs', slug='fruitdabs', glyph='APP_ICON_AI_ASSISTANT_SMALL', icon=ICON, version='2.1.2', author='rigid94',
          description="Run a Puffco Peak Pro from the phone, over the PS5's own Bluetooth",
          # About page: the game's text runs wider than the preview's, so every line here is kept short
          about=dict(by='by rigid94',
                     links=[('FruitDabs', 'rigid94', 'https://github.com/rigid94/FruitDabs')],
                     sections=[('Credits', ['FruitBasket by hadobedo', 'PuffcoBLE by Fr0st3h',
                                            'puff-studio by SoyMilkIsOk', 'Emoji: Noto Color Emoji'])],   # the README has them all
                     note='Made with FruitBasket SDK'),
          parents={4: 0, 5: 1, 6: UP}, **look.app_args(tabs=len(TAB_ICONS)))
look.use(app, TITLES, TAB_ICONS)

# ---- pictures app.c repaints. The live page's must be the first (slot 0).
HERO = 512                     # with it Home's cards end above the tab bar, with room for a name that has emoji
TEX_HERO = app.picture(Image.open(os.path.join(HERE, 'hero.png')).convert('RGBA'), 256, slot='hero')
def _dot():
    im = Image.new('RGBA', (512, 512), (0, 0, 0, 0)); ImageDraw.Draw(im).ellipse((94, 94, 418, 418), fill=(120, 120, 128, 255))
    return im.resize((128, 128), Image.LANCZOS)
TEX_DOTS = [app.picture(_dot(), 128, slot='dot%d' % i) for i in range(4)]       # a profile's colour (hero.c's pic_dot)
# four 128 x 128 quarters of one 256 x 256 picture (top left, top right, bottom left, bottom right): the colour wheel,
# and on Stats the chart in the top two
def _shapes():
    """Square, circle and cross (our own drawing, white: the image's color tints it), three across in a picture that is
    shown three times as wide as it is high. hero.c's pic_shapes draws the same."""
    S = 4; im = Image.new('RGBA', (384 * S, 128 * S), (0, 0, 0, 0)); d = ImageDraw.Draw(im); w = (255, 255, 255, 255); t = 13 * S
    def at(i, x, y): return ((64 + 128 * i + x) * S, (64 + y) * S)
    d.rectangle(at(0, -44, -44) + at(0, 44, 44), outline=w, width=t)
    d.ellipse(at(1, -48, -48) + at(1, 48, 48), outline=w, width=t)
    for sx in (-1, 1):
        d.line([at(2, -38 * sx, -38), at(2, 38 * sx, 38)], fill=w, width=t)
        for e in (-1, 1): x, y = at(2, -38 * sx * e, -38 * e); d.ellipse((x - t // 2, y - t // 2, x + t // 2, y + t // 2), fill=w)
    return im.resize((128, 128), Image.LANCZOS)
TEX_ART = [app.picture(_shapes() if i == 2 else Image.new('RGBA', (128, 128), (0, 0, 0, 255)), 128, slot='art%d' % i) for i in range(4)]

M = pt(12)                     # the pages' side margin
CW = look.W - 2 * M            # a full-width card


def action(name, title, ev, enabled, color=None, sep=True, h=None):
    return look.cell(name, title, text_color=color or look.LINK, ev=ev, enabled=enabled, sep=sep, h=h)


def solo(name, item):
    """A focusable that sits alone between groups, in a nav(None) column of its own: the game skips a lone focusable
    there (FruitBasket docs/pages.md)."""
    return stack('NAV_' + name, [item], LP(), padding=0, behaviors=[nav(None)])


def stop():
    """A place the selector can rest where Cross does nothing: the page scrolls as far as the selector goes."""
    return [focusable(), selectable(event('LOOK_NOP'))]


def card(name, kids, w, h, m=(0, 0, 0, 0), behaviors=None, binding=None):
    """A rounded tile in the cell colour; with behaviors it lights up while it has the selector."""
    bg = [rect('RECT_%sBg' % name, color=look.CELL, radius=pt(10), lp=FILL())]
    if behaviors: bg.append(rect('RECT_%sHi' % name, color=look.HILITE, radius=pt(10), lp=FILL(), binding=focus_binding()))
    return panel(name, bg + kids, LP(w, h, ha='HALIGN_LEFT', m=m), behaviors, binding)


def txt(name, raw, size, x, y, color=look.INK, binding=None, w=None, style='WIDGET_SUBHEADER_TEXT', right=False):
    return label(name, raw, style, LP(w=w, ha='HALIGN_RIGHT' if right else 'HALIGN_LEFT', va='VALIGN_TOP', m=(0, y, x, 0) if right else (x, y, 0, 0)),
                 color=color, size=size, binding=binding)


def section(name, title):
    return label(name, title.upper(), 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', m=(M + pt(4), pt(14), 0, pt(6))), color=look.GRAY, size=pt(13))


def note(name, binding, size, h, color=None, sep=True):
    """A cell with no title: one text across the row, on up to two lines (app.c breaks them: "a~n~b"), in the middle of
    the cell whether it has one line or two."""
    k = [rect('RECT_Cell', color=look.CELL, lp=FILL()),
         label('TXT_%s' % name, ' ', 'WIDGET_SUBHEADER_TEXT', LP(look.W - 2 * pt(15), ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(pt(15), 0, 0, 0)),
               color=color or look.INK, size=size, halign='LEFT', binding=binding, rich=True)]
    if sep: k.append(look.hair('RECT_Sep', LP(h=3, va='VALIGN_BOTTOM', m=(pt(15), 0, 0, 0))))
    return panel(name, k, LP(h=h))


def shortcut_cell(name, title, binding, ev, sep=True):
    """look.cell whose value is the three buttons' shapes while INT(0) is 1 (the shortcuts are on), and else the text
    (app.c: "Off", or a blank while the shapes show). The shapes are one picture three times as wide as it is high:
    the art picture's third quarter, which Stats has no other use for (the phone has no more pictures to give)."""
    x = pt(15); d = pt(19)
    k = [rect('RECT_Cell', color=look.CELL, lp=FILL()), rect('RECT_Hilite', color=look.HILITE, lp=FILL(), binding=focus_binding()),
         label('TXT_Cell', title, 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(x, 0, pt(30), 0)), color=look.LINK, size=pt(17)),
         label('TXT_Value', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, x, 0)), color=look.GRAY, size=pt(17),
               halign='RIGHT', binding=binding),
         image('IMG_%sShapes' % name, TEX_ART[2], LP(w=3 * d, h=d, ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, x - pt(4), 0)), color=look.GRAY,
               binding=bind_alpha(INT(0), {1: 100}, default=0), fill=True)]
    if sep: k.append(look.hair('RECT_Sep', LP(h=3, va='VALIGN_BOTTOM', m=(x, 0, 0, 0))))
    return panel(name, k, LP(h=pt(44)), [focusable(), selectable(event(ev))])


def small(name, text_, m=None):
    return label(name, text_, 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', m=m or (M + pt(4), pt(6), M, 0)), color=look.GRAY, size=pt(12))


def quarters(name, n, q):
    """n (2 or 4) quarters of the art picture, q units each, joined into one image (a unit of overlap hides the seams)."""
    return [image('IMG_%s%d' % (name, i), TEX_ART[i], LP(w=q + 2, h=q + 2, ha='HALIGN_LEFT', va='VALIGN_TOP', m=(q * (i % 2) - 1, q * (i // 2) - 1, 0, 0)), fill=True)
            for i in range(n)]


EMOJI_MAX = 4                  # emoji.h: EMOJI_SHOWN
NAME_E = 62                    # app.c: NAME_EMOJI_W, an emoji beside the 22 pt name
def name_line():
    """The Puffco's name. The game's fonts have no emoji (they come out as boxes), so app.c sends the name's text
    without them, paints them into PIC_ART3 (Home has no other use for it) and puts their number in the status row's
    value. One copy of the line for each number: the text, then a picture that many emoji wide, centred together
    (a label that is not stretched is as wide as its text). The copies' labels start hidden; the pictures only fade,
    since a picture that starts hidden stays blank."""
    import phonekit.ui as kit
    n = RowPaths(ROW_STATUS).value
    def text_(nm, lp, k, **kw):
        return label(nm, ' ', 'WIDGET_HEADER_TEXT', lp, color=look.INK, size=pt(22), binding=merge(bind_text(TEXT(2)), bind_if('Visible', n, k)), **kw)
    lines = [text_('TXT_Name', LP(w=look.W - 60, ha='HALIGN_CENTER'), 0, halign='CENTER')]
    for k in range(1, EMOJI_MAX + 1):
        t = text_('TXT_Name%d' % k, LP(ha='HALIGN_LEFT', va='VALIGN_CENTER'), k); kit._set_bool(t, 'Visible', False)
        e = image('IMG_Name%d' % k, TEX_ART[3], LP(w=k * NAME_E, h=NAME_E, ha='HALIGN_LEFT', va='VALIGN_CENTER'), binding=bind_alpha(n, {k: 100}, default=0), fill=True)
        lines.append(stack('STACK_Name%d' % k, [t, e], LP(ha='HALIGN_CENTER', va='VALIGN_CENTER'), horizontal=True, padding=pt(4)))
    return panel('PAN_Name', lines, LP())


def dots(x, d, path=INT(5)):
    """The four profiles' dots in one place: the one path names (profile + 1) shows."""
    return [image('IMG_PDot%d' % i, TEX_DOTS[i], LP(d, d, ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(x, 0, 0, 0)),
                  binding=bind_alpha(path, {i + 1: 100}, default=0)) for i in range(4)]


STEP = dict(minus='‹', plus='›', d=pt(28), bg=look.HILITE, key='COLOR_GRAY_MID', accent=look.LINK)
def step(name, ev, title, path, vw, h=pt(44), size=pt(17)):
    return solo(name, stepper(name, ev, title, binding=bind_text(path), w=CW, h=h, vw=vw, size=size, lp=LP(CW, h, ha='HALIGN_CENTER', m=(0, 0, 0, pt(2))), **STEP))


@app.screen
def home():
    """The hero (the device, or the heat screen), the Puffco's name and state, the profile in use with Start (with no
    Puffco connected: Scan), Boost and Stop side by side, under them the battery and the bowl; then the connection."""
    def over(name, path, y, size, style='WIDGET_SUBHEADER_TEXT'):
        return label(name, ' ', style, LP(w=410, ha='HALIGN_CENTER', m=(0, y, 0, 0)), color=look.INK, size=size,
                     halign='CENTER', binding=bind_text(path))
    # the selector starts on the hero, where Cross does nothing: opening the app never starts a cycle by itself
    # behind the hero, over the whole width: the backdrop, in two halves (app.c paints it on two pictures Home doesn't need)
    back = [image('IMG_Back%d' % i, TEX_ART[i], LP(w=look.W // 2, h=HERO, ha='HALIGN_RIGHT' if i else 'HALIGN_LEFT'), fill=True,
                  binding=bind_alpha(RowPaths(ROW_WORD).value, {1: 100, 3: 100}, default=0)) for i in range(2)]
    hero = panel('PAN_Hero', back + [image('IMG_Hero', TEX_HERO, LP(w=HERO, h=HERO, ha='HALIGN_CENTER'), fill=True,
                                    binding=bind_alpha(RowPaths(ROW_WORD).value, {2: 100, 3: 100}, default=0)),   # (hidden until its pixels are ours)
                              over('TXT_Big', TEXT(0), HERO // 2 - pt(35), pt(50), style='WIDGET_HEADER_TEXT'),
                              over('TXT_Word', RowPaths(ROW_WORD).title, HERO // 2 - pt(23), pt(32), style='WIDGET_HEADER_TEXT'),   # "Cheers!"
                              over('TXT_Sub', TEXT(9), HERO // 2 + pt(24), pt(12))], LP(h=HERO), stop())
    name = name_line()
    pw = pt(170)
    pill = panel('PAN_Pill', [rect('RECT_Pill', color=look.CELL, radius=pt(11), lp=FILL()),
                              rect('RECT_PillDot', color=GREEN, radius=pt(3), lp=LP(pt(6), pt(6), ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(pt(11), 0, 0, 0)),
                                   binding=shown_if(ON)),
                              label('TXT_Pill', ' ', 'WIDGET_SUBHEADER_TEXT', LP(w=pw - pt(26), ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, pt(6), 0)),
                                    color=look.INK, size=pt(10), halign='CENTER', binding=bind_text(TEXT(5)))],
                 LP(pw, pt(22), ha='HALIGN_CENTER', m=(0, pt(4), 0, pt(8))))
    # one button, two names: app.c takes a press as what the button said (EV_PUFFCO_START)
    start = panel('PAN_Start', [rect('RECT_StartBg', color=look.LINK, radius=pt(13), lp=FILL()),
                                label('TXT_Start', 'START', 'WIDGET_HEADER_TEXT', CENTER(), color=look.INK, size=pt(12), binding=shown_if(ON2)),
                                label('TXT_Scan', 'SCAN', 'WIDGET_HEADER_TEXT', CENTER(), color=look.INK, size=pt(12), binding=shown_if(ON2, off=True))],
                  LP(pt(74), pt(26), ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, pt(12), 0)))
    # where the profile's dot goes, with no Puffco: a small radar (plain discs, the phone has no more pictures to give)
    def disc(i, d, alpha): return rect('RECT_Radar%d' % i, color=look.LINK, radius=d // 2, alpha=alpha, lp=CENTER(d, d))
    radar = panel('PAN_Radar', [disc(0, pt(38), 18), disc(1, pt(24), 35), disc(2, pt(9), 100)],
                  LP(pt(46), pt(46), ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(pt(8), 0, 0, 0)), binding=shown_if(ON2, off=True))
    prof = card('BTN_Start', dots(pt(8), pt(46)) + [radar,
        label('TXT_Card', ' ', 'WIDGET_SUBHEADER_TEXT', LP(w=CW - pt(160), ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(pt(62), 0, 0, 0)),
              color=look.INK, size=pt(14), binding=bind_text(TEXT(8)), rich=True), start],
        CW, pt(62), m=(M, 0, 0, pt(8)), behaviors=[focusable(), selectable(event('PUFFCO_START'))])
    hw = (CW - pt(10)) // 2; th = pt(90); mw = hw - pt(28)
    def tile(nm, title, value, sub, bar, color, m=(0, 0, 0, 0)):
        return card('PAN_' + nm, [txt('TXT_%sT' % nm, title, pt(13), pt(14), pt(10), look.GRAY),
                                  txt('TXT_' + nm, ' ', pt(26), pt(14), pt(27), binding=bind_text(value), style='WIDGET_HEADER_TEXT'),
                                  meter('METER_' + nm, mw, 8, color=color, binding=bind_meter(bar, INT(1)),
                                        lp=LP(mw, 8, ha='HALIGN_LEFT', va='VALIGN_TOP', m=(pt(14), pt(62), 0, 0))),
                                  txt('TXT_%sSub' % nm, ' ', pt(11), pt(14), pt(72), look.GRAY, binding=bind_text(sub))], hw, th, m=m)
    tiles = stack('STACK_Tiles', [tile('Batt', 'Battery', TEXT(6), TEXT(1), INT(0), GREEN),
                                  tile('Bowl', 'Bowl', TEXT(7), TEXT(4), INT(4), look.RED, m=(pt(10), 0, 0, 0))],
                  LP(ha='HALIGN_LEFT', m=(M, 0, 0, pt(4))), horizontal=True, padding=0)
    def half(nm, title, ev, color, m=(0, 0, 0, 0)):                # a button half as wide as the page, gray with no Puffco
        return card('BTN_' + nm, [label('TXT_' + nm, title, 'WIDGET_SUBHEADER_TEXT', CENTER(), color=color, size=pt(15), binding=shown_if(ON2)),
                                  label('TXT_%sOff' % nm, title, 'WIDGET_SUBHEADER_TEXT', CENTER(), color=look.GRAY, size=pt(15), binding=shown_if(ON2, off=True))],
                    hw, pt(34), m=m, behaviors=[focusable(), selectable(event(ev))], binding=enabled_if(ON))
    heat = stack('STACK_Heat', [half('Boost', 'Boost', 'PUFFCO_BOOST', look.LINK),
                                half('Stop', 'Stop Heating', 'PUFFCO_STOP', look.RED, m=(pt(10), 0, 0, 0))],
                 LP(ha='HALIGN_LEFT', m=(M, 0, 0, pt(8))), horizontal=True, padding=0, behaviors=[row_nav()])
    h = pt(42)
    conn = look.group('Conn', [note('ROW_Status', bind_text(RowPaths(ROW_STATUS).title), pt(15), pt(62), color=look.GRAY),
                               action('ROW_Switch', 'Switch Puffco', 'PUFFCO_SWITCH', None, h=h),
                               action('ROW_Rename', 'Rename This Puffco', 'PUFFCO_RENAME', ON, h=h),
                               action('ROW_Disc', 'Disconnect', 'PUFFCO_DISCONNECT', ON, h=h),
                               action('ROW_Forget', 'Forget This Puffco', 'PUFFCO_FORGET', None, color=look.RED, h=h),
                               action('ROW_Off', 'Power Off the Puffco', 'PUFFCO_POWEROFF', ON, color=look.RED, sep=False, h=h)])
    return stack('STACK_Home', [solo('Hero', hero), name, pill, solo('Start', prof), heat, tiles,
                                section('SEC_Conn', 'Connection'), conn], LP(), padding=0)


@app.page(1)
def profiles():
    """The four profiles, each in its colour (Cross switches to it; the one in use has a ring round its dot), and a
    row that opens the editor. The rows are the list's rows 0..3: the texts are all taken."""
    def row(i):
        r = RowPaths(i); d = pt(44)
        k = [rect('RECT_PBg%d' % i, color=look.CELL, radius=pt(10), lp=FILL()),
             rect('RECT_PHi%d' % i, color=look.HILITE, radius=pt(10), lp=FILL(), binding=focus_binding()),
             image('IMG_Dot%d' % i, TEX_DOTS[i], LP(d, d, ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(pt(8), 0, 0, 0))),
             txt('TXT_PName%d' % i, ' ', pt(17), pt(60), pt(9), binding=bind_text(r.title)),
             txt('TXT_PHeat%d' % i, ' ', pt(13), pt(60), pt(32), look.GRAY, binding=bind_text(r.subtitle))]
        return panel('ROW_P%d' % i, k, LP(CW, pt(56), ha='HALIGN_CENTER', m=(0, 0, 0, pt(6))), [focusable(), selectable(event('PUFFCO_PROF%d' % i))],
                     binding=enabled_if(ON))
    pick = stack('GRP_Pick', [row(i) for i in range(4)], LP(), padding=0, behaviors=[nav(None)])
    edit = look.group('PEdit', [look.cell('ROW_PEdit', 'Edit Profiles', value='›', text_color=look.LINK, ev='PUFFCO_EDIT', sep=False)])
    return stack('STACK_Profiles', [section('SEC_PPick', 'On the Puffco'), pick, small('TXT_PNote', 'Cross switches to a profile.', (M + pt(4), 0, M, pt(4))),
                                    section('SEC_PEdit', 'Change Them'), edit], LP(), padding=0)


@app.page(2)
def lights():
    """The lantern (on / off, its colour on the wheel, its mood), brightness, stealth mode."""
    h = pt(44)
    def sw(name, title, ev, bit, sep=True):
        # A row with a switch: the row itself holds the selector (a group steps through the focusables that are its
        # own children, so the switch goes inside the row, not the row inside a panel with the switch).
        on = lambda: bind_alpha(INT(0), {v: 100 for v in range(4) if v & bit}, default=0)
        x = pt(15)
        def title_(nm, color, binding):
            return label(nm, title, 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(x, 0, pt(76), 0)), color=color, size=pt(17), binding=binding)
        k = [rect('RECT_Cell', color=look.CELL, lp=FILL()), rect('RECT_Hilite', color=look.HILITE, lp=FILL(), binding=focus_binding()),
             title_('TXT_Cell', look.INK, shown_if(ON2)), title_('TXT_CellOff', look.GRAY, shown_if(ON2, off=True)),
             switch('SW_' + name, on, w=pt(46), h=pt(26), on_color=GREEN,
                    lp=LP(pt(46), pt(26), ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, x, 0)))]
        if sep: k.append(look.hair('RECT_Sep', LP(h=3, va='VALIGN_BOTTOM', m=(x, 0, 0, 0))))
        return panel(name, k, LP(h=h), [focusable(), selectable(event(ev))], binding=enabled_if(ON2))
    lantern = look.group('Lantern', [sw('ROW_Lantern', 'Lantern', 'PUFFCO_LANTERN', 1),
                                     look.cell('ROW_LColor', 'Lantern Color', value_binding=bind_text(TEXT(6)), ev='PUFFCO_LCOLOR', enabled=ON2, h=h, sep=False)])
    stealth = look.group('Stealth', [sw('ROW_Stealth', 'Stealth Mode', 'PUFFCO_STEALTH', 2, sep=False)])
    return stack('STACK_Lights', [section('SEC_Lantern', 'Lantern'), lantern, panel('PAN_LGap0', [], LP(h=pt(8))),
                                  step('LMood', 'PUFFCO_LMOOD', 'Mood Light', TEXT(7), pt(110)),
                                  step('LTempo', 'PUFFCO_LTEMPO', 'Tempo', TEXT(8), pt(84)), section('SEC_LBri', 'All Lights'),
                                  step('LBri', 'PUFFCO_BRT', 'Brightness', TEXT(1), pt(84)), panel('PAN_LGap', [], LP(h=pt(8))),
                                  stealth, small('TXT_StealthNote', 'Stealth keeps the lights dark while it heats.'),
                                  label('TXT_LStatus', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', m=(M + pt(4), pt(14), M, 0)), color=look.GRAY,
                                        size=pt(13), binding=bind_text(TEXT(5)))], LP(), padding=0)


@app.page(3)
def stats():
    """Dabs: the device's count, an average, a chart of the last 14 days, today and the streaks (counted on the PS5,
    from the days the app saw the Puffco); then the device and the app's options."""
    hw = (CW - pt(10)) // 2; th = pt(78); q = CW // 2
    def tile(nm, title, path, w, m=(0, 0, 0, 0), behaviors=None, extra=()):
        return card('PAN_' + nm, [txt('TXT_%sT' % nm, title, pt(13), pt(14), pt(9), look.GRAY),
                                  txt('TXT_' + nm, ' ', pt(24), pt(14), pt(28), binding=bind_text(path), style='WIDGET_HEADER_TEXT')] + list(extra), w, th, m=m,
                    behaviors=behaviors)
    total = tile('STotal', 'Lifetime Dabs', TEXT(0), CW, m=(M, pt(10), 0, pt(10)), behaviors=stop(),
                 extra=[txt('TXT_SAvgT', 'A Day', pt(11), pt(14), pt(9), look.GRAY, right=True),
                        txt('TXT_SAvg', ' ', pt(17), pt(14), pt(30), binding=bind_text(TEXT(9)), right=True)])
    chart = panel('PAN_Chart', quarters('Chart', 2, q), LP(w=CW, h=q, ha='HALIGN_LEFT', m=(M, 0, 0, 0)))
    row1 = stack('STACK_SRow1', [tile('SToday', 'Today', TEXT(6), hw), tile('SStreak', 'Streak', TEXT(7), hw, m=(pt(10), 0, 0, 0))],
                 LP(ha='HALIGN_LEFT', m=(M, pt(8), 0, pt(10))), horizontal=True, padding=0)
    row2 = stack('STACK_SRow2', [tile('SBest', 'Best Streak', TEXT(1), hw), tile('SSession', 'This Session', TEXT(4), hw, m=(pt(10), 0, 0, 0))],
                 LP(ha='HALIGN_LEFT', m=(M, 0, 0, pt(4))), horizontal=True, padding=0)
    w = look.W - 2 * pt(15); dh = int(2 * pt(17) * 1.34) + 2 * pt(10)       # (a line of game text is ~1.34 x the point size)
    def col(n, raw, color, ha, b=None):
        return label(n, raw, 'WIDGET_SUBHEADER_TEXT', LP(w, ha='HALIGN_LEFT', va='VALIGN_TOP', m=(pt(15), pt(10), 0, 0)), color=color,
                     size=pt(17), halign=ha, binding=b, rich=True)
    dev = look.group('SDev', [panel('PAN_SDev', [rect('RECT_Cell', color=look.CELL, lp=FILL()), col('TXT_SDevT', 'Firmware~n~Chamber', look.INK, 'LEFT'),
                                                 col('TXT_SDevV', ' ', look.GRAY, 'RIGHT', bind_text(TEXT(8))),
                                                 look.hair('RECT_Sep', LP(h=3, va='VALIGN_BOTTOM', m=(pt(15), 0, 0, 0)))], LP(h=dh)),
                              look.cell('ROW_Units', 'Temperatures', value_binding=bind_text(TEXT(5)), text_color=look.LINK, ev='PUFFCO_UNITS'),
                              shortcut_cell('ROW_Shortcut', 'L3 Shortcuts', bind_text(TEXT(2)), 'PUFFCO_SHORTCUT', sep=False)])
    return stack('STACK_Stats', [solo('STotal', total), chart, small('TXT_SCap', 'Dabs a day, the last 14 days. Today is on the right.', (M + pt(4), pt(4), 0, 0)),
                                 row1, row2, section('SEC_SDev', 'Puffco and App'), dev,
                                 small('TXT_SNote', 'Hold L3 and one of them for a second, phone away: start, stop, boost.')], LP(), padding=0)

def first_row_stays(rows, name):
    """A list whose first row always shows (app.c never sends none). On entering a page the selector goes to its first
    button that cannot be hidden; list_view's rows all can, so on a page that is only a list it went nowhere."""
    r = named([rows], name + '_R0'); drop(r, 'BindingSet'); set_bool(r, 'Visible', True)
    return rows


@app.page(4)
def choose():
    # app.c opens this page for Scan (the Start card's button) and "Switch Puffco" and fills the rows (phone_list_row): first one
    # that says it is scanning, then the Puffcos in range and a row to scan again
    # A row is list_view's own, but for its icon: the name's emoji, a picture four emoji wide right after the title
    # (app.c paints row i's into the dots' and the art's pictures, which this page has no other use for).
    strips = TEX_DOTS + TEX_ART[:3]
    def row(r):
        size, h, x, e = 36, 112, 28, 44
        shown = merge(S('BindingSet', S('LinkRequests', icon_map(r.icon, strips))), bind_if('Visible', r.icon, 2, op='GREATER_EQUAL'))
        return [stack('STACK_Title', [label('TXT_Title', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', va='VALIGN_CENTER'), color='COLOR_PURE_WHITE', size=size,
                                            binding=bind_text(r.title)),
                                      image('IMG_Emoji', strips[0], LP(EMOJI_MAX * e, e, ha='HALIGN_LEFT', va='VALIGN_CENTER'), binding=shown, fill=True)],
                      LP(ha='HALIGN_LEFT', va='VALIGN_TOP', m=(x, h // 2 - size - 8, 0, 0)), horizontal=True, padding=10),
                label('TXT_Chevron', '\u203a', 'WIDGET_HEADER_TEXT', LP(ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, 28, 0)), color=look.GRAY, size=size + 8),
                label('TXT_Sub', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_STRETCH', va='VALIGN_TOP', m=(x, h // 2 + 2, 64, 0)), color=look.GRAY, size=28,
                      binding=bind_text(r.subtitle), ellipsis=True)]
    rows = list_view('LIST_Puffcos', rows=7, focus_events=False, bg=look.CELL, focus_bg=look.HILITE, sub_color=look.GRAY, row=row)
    return stack('STACK_Choose', [look.section('SEC_Choose', 'Puffcos in Range'), first_row_stays(rows, 'LIST_Puffcos')], LP(), padding=0)


@app.page(5)
def edit():
    """One profile: which (Left / Right), its temperature and time (Left / Right), its light's mood and tempo
    (Left / Right) and colour (the wheel), its name (the keyboard), and Save. app.c keeps what was changed until it is saved or the page
    is left. The dot in the head plays the mood chosen."""
    head = card('PAN_EHead', dots(pt(8), pt(46)) + [
        label('TXT_EHead', ' ', 'WIDGET_SUBHEADER_TEXT', LP(w=CW - pt(80), ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(pt(62), 0, 0, 0)),
              color=look.GRAY, size=pt(14), binding=bind_text(TEXT(5)), rich=True)], CW, pt(62), m=(M, pt(10), 0, pt(8)))
    rows = look.group('ERows', [look.cell('ROW_EColor', 'Color', value_binding=bind_text(TEXT(6)), text_color=look.LINK, ev='PUFFCO_ECOLOR'),
                                action('ROW_EName', 'Rename', 'PUFFCO_ENAME', None),
                                action('ROW_ESave', 'Save to the Puffco', 'PUFFCO_ESAVE', None, sep=False)])
    return stack('STACK_Edit', [head, step('EProf', 'PUFFCO_EPROF', 'Profile', TEXT(0), pt(150)),
                                step('ETemp', 'PUFFCO_ETEMP', 'Temperature', TEXT(1), pt(84)),
                                step('ETime', 'PUFFCO_ETIME', 'Time', TEXT(4), pt(84)),
                                step('EMood', 'PUFFCO_EMOOD', 'Mood Light', TEXT(7), pt(110)),
                                step('ETempo', 'PUFFCO_ETEMPO', 'Tempo', TEXT(8), pt(84)), panel('PAN_EGap', [], LP(h=pt(8))), rows], LP(), padding=0)


@app.page(6)
def color():
    """A colour: the wheel with a marker on it, then Hue, Saturation and Brightness (Left / Right), a few presets, Save
    and Cancel (Circle cancels too)."""
    WHEEL = 440; q = WHEEL // 2
    name = label('TXT_CName', ' ', 'WIDGET_HEADER_TEXT', LP(w=look.W - 60, ha='HALIGN_CENTER', m=(0, pt(6), 0, pt(4))), color=look.INK,
                 size=pt(17), halign='CENTER', binding=bind_text(TEXT(1)))
    wheel = panel('PAN_Wheel', quarters('Wheel', 4, q), LP(w=WHEEL, h=WHEEL, ha='HALIGN_CENTER', m=(0, 0, 0, pt(6))))
    h = pt(40)
    acts = look.group('CActs', [action('ROW_CSave', 'Save', 'PUFFCO_CSAVE', None, h=h),
                                action('ROW_CCancel', 'Cancel', 'PUFFCO_CCANCEL', None, color=look.RED, sep=False, h=h)])
    return stack('STACK_Color', [name, wheel, step('CHue', 'PUFFCO_HUE', 'Hue', TEXT(6), pt(84), h=h, size=pt(16)),
                                 step('CSat', 'PUFFCO_SAT', 'Saturation', TEXT(7), pt(84), h=h, size=pt(16)),
                                 step('CVal', 'PUFFCO_VAL', 'Brightness', TEXT(5), pt(84), h=h, size=pt(16)),
                                 step('CPre', 'PUFFCO_PRESET', 'Presets', TEXT(0), pt(110), h=h, size=pt(16)), acts], LP(), padding=0)


if __name__ == '__main__':
    app.main()
