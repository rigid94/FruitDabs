/* hero.h - FruitDabs' moving pictures, drawn in C and sent to the phone as BC7.
   The hero (Home's picture, 256 x 256): a Peak Pro (our own drawing of one: the base with its light band, the chamber
   and its cap, the glass with its percolator) inside a ring. The ring is the Puffco's light: the heat profile's
   colour, and for a mood light its colours going round; the band and the glass take them too. A radar while the app
   looks for a Puffco; while it heats, an arc that grows with the temperature, the dial filling with glowing liquid and
   embers flying off the arc's head; a swirl of vapor and a countdown once it is ready; a burst when the cycle ends.
   The numbers are labels over it (layout.py), so they stay sharp. Outside the ring it is see-through: behind it, over
   the phone's whole width, is the backdrop (256 x 128, two tiles side by side), which moves in its own way at rest
   (slow ribbons of light), while it heats (heat and embers rising) and at temperature (clouds and waves off the ring).
   Also: the profiles' colour dots, the colour palette and the chart of dabs a day. */
#ifndef FRUITDABS_HERO_H
#define FRUITDABS_HERO_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define HERO_N    256
#define HERO_BC7  (HERO_N * HERO_N)        /* bytes of a 256 x 256 BC7 picture (16 bytes per 4 x 4 block) */
#define TILE_N    128
#define TILE_BC7  (TILE_N * TILE_N)        /* and of a 128 x 128 one */
#define BACK_W    (2 * TILE_N)             /* the backdrop: two tiles for a place BACK_UW x BACK_UH layout units big */
#define BACK_H    TILE_N
#define BACK_UW   864
#define BACK_UH   512

enum { HERO_OFFLINE, HERO_SEARCH, HERO_IDLE, HERO_PREHEAT, HERO_ACTIVE, HERO_DONE };

#define HERO_RUN  32                       /* the most colours a mood light plays */
typedef struct {
    int     mode;           /* HERO_* */
    float   since;          /* seconds in this mode (what fades in, the burst) */
    float   heat;           /* HERO_PREHEAT: 0 at the temperature it started from .. 1 at the target (after it: where it got to) */
    float   left;           /* HERO_ACTIVE: the part of the cycle still to go, 1 -> 0 */
    uint8_t rgb[3];         /* the heat profile's colour */
    bool    mood;           /* a mood light whose colours are not known: the ring goes through the hues */
    float   boost;          /* seconds since a boost, below 0: none */
    int     nrun;           /* a mood light's colours (2 or more: the ring and the band show them in turn) */
    float   turn;           /* how far round they have gone, 0..1 */
    uint8_t run[HERO_RUN][3];
    int     was;            /* the mode before it, whose backdrop fades out as this one's comes in */
} hero_t;

/* one frame at time t (seconds) into rgba (HERO_N x HERO_N x 4): opaque inside the ring; outside it only the light it
   gives off, the rest clear */
void hero_render(uint8_t *rgba, const hero_t *h, double t);
/* the backdrop's frame into rgba (BACK_W x BACK_H x 4, opaque, black where there is nothing) */
void back_render(uint8_t *rgba, const hero_t *h, double t);
/* does this moment have a backdrop? (none with no Puffco, nor while the app looks for one) */
bool back_any(const hero_t *h);

/* n x n pixels of rgba (stride pixels a row) -> BC7 mode 6 in the texture's tiled order. prev (n x n, may be
   NULL) skips the 4 x 4 blocks that did not change since the last call; returns how many blocks were encoded */
int pic_bc7(const uint8_t *rgba, int stride, int n, uint8_t *out, uint32_t *prev);
/* TILE_N x TILE_N pixels with their alpha -> BC7 (a clear pixel takes its block's colour: no dark edge) */
void pic_bc7a(const uint8_t *rgba, uint8_t *out);
/* a TILE_N disc in rgb on transparency (a profile's colour); ring: a white outline (the profile in use) */
void pic_dot(const uint8_t rgb[3], bool ring, uint8_t *out);
/* a square, a circle and a cross, white on transparency, three across in a TILE_N picture that is shown three times
   as wide as it is high (the shortcuts' buttons) */
void pic_shapes(uint8_t *out);
/* the palette: PAL_ROWS x PAL_COLS colours. The top row has the presets (peak_colour_value) but White, and two more;
   under it two rows of the same mixed with white, then three with less light */
#define PAL_COLS 11
#define PAL_ROWS 6
#define PAL_MINE PAL_ROWS                                          /* the row under them: the user's own colours */
void pal_rgb(int row, int col, uint8_t rgb[3]);
void pal_name(int row, int col, char *out, size_t n);              /* "Teal", "Light Teal", "Dim Teal" */
bool pal_find(const uint8_t rgb[3], int *row, int *col);           /* the place of exactly this colour */
/* its picture (HERO_N x HERO_N on black, shown PAL_SX x PAL_SY units a pixel): a bar in rgb, the colour chosen, over the
   colours, and under them the user's own n, with the places still free; the one at (col, row), which may lie between
   two, stands out in a white frame while on > 0 */
#define PAL_X 7                                                    /* layout.py's color() has the same numbers */
#define PAL_Y 48
#define PAL_W 22
#define PAL_H 27
#define PAL_GAP 8                                                  /* between the palette and the user's row */
#define PAL_SX 3.2f
#define PAL_SY 2.0f
void pic_palette(uint8_t *rgba, float col, float row, float on, const uint8_t rgb[3], const uint8_t (*mine)[3], int n);
/* the chart into the top half of a HERO_N frame (256 x 128): n bars of vals (dabs a day, oldest first, the last one
   today), a dashed line at avg (<= 0: none); grow 0..1 raises the bars (they come up one after another) */
void pic_chart(uint8_t *rgba, const int *vals, int n, float avg, float grow);
#ifdef HERO_TOOLS
void pic_icon(uint8_t *rgba, int n);                              /* the home icon, n x n (tools/make_icon.py) */
#endif
void hsv_rgb(float h, float s, float v, uint8_t rgb[3]);          /* hue in degrees, s and v 0..1 */
void rgb_hsv(const uint8_t rgb[3], float *h, float *s, float *v);
#endif
