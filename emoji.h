/* emoji.h - the emoji in a name. No font of the game's has them (they come out as boxes), so the app draws them
   itself: a name's text goes to its label without them, and they go beside it as a picture. Their pictures are Noto
   Color Emoji's, made into build/emoji_data.h by tools/emoji.py. */
#ifndef FRUITDABS_EMOJI_H
#define FRUITDABS_EMOJI_H
#include <stddef.h>
#include <stdint.h>

#define EMOJI_SHOWN 4       /* the emoji a name shows (layout.py: EMOJI_MAX) */

/* name -> text: the name without its emoji, and without what only shapes one (variation selectors, joiners, skin
   tones); the spaces that leaves are closed up. ids: the emoji in order, up to max of them (max 0: none wanted). An
   emoji joined to the one before it (a family, a profession) counts as that one. Returns how many ids it filled. */
int emoji_split(const char *name, char *text, size_t cap, uint16_t *ids, int max);
/* k emoji side by side from the left, in a TILE_N picture (BC7) that is shown `slots` times as wide as it is high */
void pic_emoji(const uint16_t *ids, int k, int slots, uint8_t *out);
#endif
