# FruitDabs' home icon and Home's still picture, from hero.c's own drawing of the device (our drawing of a Peak Pro).
# python3 tools/make_icon.py <dir of build/host/hero_preview's files> icon.png hero.png   ("make art" runs it)
import os, sys
from PIL import Image
d, icon, hero = sys.argv[1], sys.argv[2], sys.argv[3]
def raw(name):
    im = Image.frombytes('RGBA', (256, 256), open(os.path.join(d, name), 'rb').read())
    return Image.alpha_composite(Image.new('RGBA', im.size, (0, 0, 0, 255)), im).convert('RGB')      # (the hero is see-through outside its ring)
raw('icon.rgba').save(icon)
raw('hero_00_offline.rgba').save(hero)        # the device with no link: what Home shows until its first frame
print('wrote', icon, hero)
