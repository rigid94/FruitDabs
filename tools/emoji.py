#!/usr/bin/env python3
"""build/emoji_data.h: the emoji the app draws itself (emoji.c), since no font of the game's has them.

Every single-character emoji and every flag of Unicode's emoji-test.txt, drawn with the Noto Color Emoji font that is
installed on the build machine (Debian / Ubuntu: fonts-noto-color-emoji and unicode-data), 32 x 32 pixels in 16 colors
each: a 16-entry RGBA palette (straight alpha) and 4 bits a pixel, 576 bytes an emoji.

  emoji.py out.h            the table
  emoji.py --sheet out.png  a sheet of some of them, as stored, to look at
"""
import os, re, sys
from PIL import Image, ImageDraw, ImageFont

FONT = os.environ.get('EMOJI_FONT', '/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf')
TEST = os.environ.get('EMOJI_TEST', '/usr/share/unicode/emoji/emoji-test.txt')
N, COLORS = 32, 16
RI0, RI1 = 0x1F1E6, 0x1F1FF


def keys():
    """(key, text) of each emoji: a character from U+2000 up (alone, or with U+FE0F), or a flag's two letters."""
    out = {}
    for line in open(TEST, encoding='utf-8'):
        m = re.match(r'([0-9A-F ]+); fully-qualified', line)
        if not m: continue
        c = [int(x, 16) for x in m.group(1).split()]
        if len(c) == 2 and c[1] == 0xFE0F: c = c[:1]
        if len(c) == 1 and c[0] >= 0x2000 and not RI0 <= c[0] <= RI1: out[c[0]] = ''.join(map(chr, [int(x, 16) for x in m.group(1).split()]))
        elif len(c) == 2 and all(RI0 <= x <= RI1 for x in c): out[0x80000000 | (c[0] - RI0) * 26 + (c[1] - RI0)] = chr(c[0]) + chr(c[1])
    return sorted(out.items())


def draw(font, text):
    """The emoji in the font's own cell (136 x 128 at its one size), centred in a square, N x N."""
    im = Image.new('RGBA', (200, 200), (0, 0, 0, 0))
    ImageDraw.Draw(im).text((32, 32), text, font=font, embedded_color=True)
    box = im.getbbox()
    if not box: return None
    cell = im.crop((32, 32 + CELL_Y, 32 + 136, 32 + CELL_Y + 136))
    return cell.resize((N, N), Image.LANCZOS)


def pack(im):
    """-> (palette: 64 bytes, pixels: N * N / 2 bytes, the image as stored). Index 0 is fully transparent."""
    a = im.getchannel('A')
    q = im.quantize(COLORS - 1, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE)
    pal = q.getpalette('RGBA')[:4 * (COLORS - 1)]; pal += [0] * (4 * (COLORS - 1) - len(pal))
    idx = [0 if av < 24 else 1 + p for p, av in zip(q.getdata(), a.getdata())]
    pal = [0, 0, 0, 0] + pal
    px = bytes(idx[i] | idx[i + 1] << 4 for i in range(0, N * N, 2))
    back = Image.new('RGBA', (N, N)); back.putdata([tuple(pal[4 * i:4 * i + 4]) for i in idx])
    return bytes(pal), px, back


def main():
    global CELL_Y
    font = ImageFont.truetype(FONT, 109)
    # where the font's cell sits under PIL's text origin: the union of some full-height emoji
    u = None
    for t in '😀🟥⬛🔥💦🌋':
        im = Image.new('RGBA', (200, 200), (0, 0, 0, 0)); ImageDraw.Draw(im).text((32, 32), t, font=font, embedded_color=True)
        b = im.getbbox(); u = b if u is None else (min(u[0], b[0]), min(u[1], b[1]), max(u[2], b[2]), max(u[3], b[3]))
    CELL_Y = (u[1] + u[3]) // 2 - 32 - 68
    ks = keys(); rows = []
    for k, t in ks:
        im = draw(font, t)
        if im is not None: rows.append((k, t) + pack(im))
    if sys.argv[1] == '--sheet':
        pick = [r for r in rows if r[1] in '💦🌋😀🔥❤️☺️⭐✅🍑🍇🍓🌈💨🥦🍯💎👽🤖🎃🧊🌊⚡🌙☀️🍄🪩🫠🥶'] + [r for r in rows if r[0] & 0x80000000][:6] + rows[::97]
        W = 12; sh = Image.new('RGBA', (W * 136, ((len(pick) + W - 1) // W) * 136), (11, 14, 19, 255))
        for i, r in enumerate(pick): sh.alpha_composite(r[4].resize((128, 128), Image.BILINEAR), (i % W * 136 + 4, i // W * 136 + 4))
        sh.save(sys.argv[2]); print('cell y', CELL_Y, 'box', u, len(rows), 'emoji'); return
    with open(sys.argv[1], 'w') as f:
        f.write('// made by tools/emoji.py from Noto Color Emoji (SIL Open Font License 1.1) and Unicode emoji-test.txt: do not edit\n')
        f.write('#define EMOJI_COUNT %d\n#define EMOJI_PX %d\n#define EMOJI_BYTES %d\n' % (len(rows), N, 64 + N * N // 2))
        f.write('static const uint32_t EMOJI_KEY[EMOJI_COUNT] = {\n')
        for i in range(0, len(rows), 12): f.write(' ' + ''.join(' 0x%X,' % r[0] for r in rows[i:i + 12]) + '\n')
        f.write('};\nstatic const uint8_t EMOJI_DATA[EMOJI_COUNT][EMOJI_BYTES] = {\n')
        for r in rows: f.write(' "' + ''.join('\\%o' % b for b in r[2] + r[3]) + '",\n')
        f.write('};\n')
    print('%d emoji, %d bytes' % (len(rows), len(rows) * (64 + N * N // 2)))


main()
