# python3 tools/hero_sheet.py <dir of build/host/hero_preview's files> <out.png>: its pictures on one sheet, and a check
# of the BC7 encoder against FruitBasket's decoder (FRUITBASKET: its source, by default ../fruitbasket-v0.3.7-official).
import glob, os, sys
import numpy as np
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.environ.get('FRUITBASKET') or os.path.join(HERE, '..', '..', 'fruitbasket-v0.3.7-official'), 'sdk', 'layout'))
from phonekit import picture
d, out = sys.argv[1], sys.argv[2]
def raw(f): return np.frombuffer(open(f, 'rb').read(), np.uint8).reshape(256, 256, 4)
def dec(f, n): return picture.decode_bc7_mode6(open(f, 'rb').read(), n // 4, n // 4)
frames = sorted(glob.glob(os.path.join(d, 'hero_*.rgba')))
tiles = []
for f in frames:                                  # as the phone shows it: over the backdrop, stretched over the whole width
    k = os.path.basename(f).split('_')[1]
    b = Image.fromarray(np.frombuffer(open(os.path.join(d, 'back_%s.rgba' % k), 'rb').read(), np.uint8).reshape(128, 256, 4)).resize((432, 256), Image.BILINEAR)
    b.alpha_composite(Image.fromarray(raw(f)), (88, 0)); tiles.append(b.convert('RGB'))
b = dec(os.path.join(d, 'hero_06.bc7'), 256); a = raw(frames[6])
err = np.abs(b[:, :, :3].astype(int) * b[:, :, 3:] // 255 - a[:, :, :3].astype(int) * a[:, :, 3:] // 255)
print('BC7 against the frame: mean error %.2f, worst %d, alpha in the middle %d' % (err.mean(), err.max(), b[128, 128, 3]))
z = Image.new('RGBA', (256, 256), (0, 70, 90, 255)); z.alpha_composite(Image.fromarray(b)); tiles.append(z.convert('RGB'))   # (over a plain color: its edges)
tiles.append(Image.fromarray(raw(os.path.join(d, 'palette.rgba'))[:, :, :3]))
for f in ('chart.rgba', 'chart_half.rgba'): tiles.append(Image.fromarray(raw(os.path.join(d, f))[:, :, :3]))
for f in ('dot_ring.bc7', 'dot.bc7'):
    t = Image.fromarray(dec(os.path.join(d, f), 128)); bg = Image.new('RGBA', (256, 256), (17, 19, 24, 255)); bg.alpha_composite(t, (64, 64)); tiles.append(bg.convert('RGB'))
cols = 4; rows = (len(tiles) + cols - 1) // cols
sheet = Image.new('RGB', (cols * 440, rows * 264), (0, 0, 0))
for i, t in enumerate(tiles): sheet.paste(t, (i % cols * 440, i // cols * 264))
sheet.save(out); print('sheet', sheet.size, len(tiles), 'pictures')
