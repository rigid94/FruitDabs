// The pictures of hero.c on a PC: build/host/hero_preview <dir> writes raw frames (see tools/hero_sheet.py, which
// puts them on one sheet and checks the BC7 by decoding it with FruitBasket's own decoder).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hero.h"
static uint8_t back[BACK_W * BACK_H * 4], rgba[HERO_N * HERO_N * 4], bc7[HERO_BC7], dot[TILE_BC7];
static void put(const char *dir, const char *name, const void *p, size_t n) {
    char f[512]; snprintf(f, sizeof f, "%s/%s", dir, name);
    FILE *o = fopen(f, "wb"); if (!o) { perror(f); exit(1); }
    fwrite(p, 1, n, o); fclose(o);
}
int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    static const struct { const char *name; hero_t h; double t; } S[] = {
        { "offline", { HERO_OFFLINE, 5, 0, 1, { 0, 255, 150 }, false, -1 }, 1.0 },
        { "search", { HERO_SEARCH, 5, 0, 1, { 0, 255, 150 }, false, -1 }, 2.3 },
        { "idle", { HERO_IDLE, 5, 0, 1, { 0, 255, 150 }, false, -1 }, 3.1 },
        { "idle_low", { HERO_IDLE, 5, 0, 1, { 255, 0, 160 }, false, -1 }, 4.4 },
        { "idle_mood", { HERO_IDLE, 5, 0, 1, { 255, 255, 255 }, true, -1 }, 5.0 },
        { "preheat_a", { HERO_PREHEAT, 0.3f, 0.05f, 1, { 255, 80, 0 }, false, -1 }, 6.0 },
        { "preheat_b", { HERO_PREHEAT, 6, 0.45f, 1, { 255, 80, 0 }, false, -1 }, 7.7 },
        { "preheat_c", { HERO_PREHEAT, 12, 0.9f, 1, { 128, 0, 255 }, false, 0.3f }, 9.2 },
        { "active_a", { HERO_ACTIVE, 3, 1, 0.8f, { 0, 200, 255 }, false, -1 }, 10.4 },
        { "active_mood", { HERO_ACTIVE, 20, 1, 0.3f, { 255, 255, 255 }, true, -1 }, 12.9 },
        { "done_a", { HERO_DONE, 0.35f, 1, 0, { 255, 200, 0 }, false, -1 }, 14.0 },
        { "done_b", { HERO_DONE, 1.3f, 1, 0, { 255, 200, 0 }, false, -1 }, 15.0 },
        { "idle_run", { .mode = HERO_IDLE, .since = 5, .left = 1, .rgb = { 255, 0, 160 }, .boost = -1, .nrun = 6, .turn = 0.1f,
                        .run = { { 255, 0, 160 }, { 255, 120, 0 }, { 255, 230, 0 }, { 0, 220, 120 }, { 0, 160, 255 }, { 140, 0, 255 } } }, 5.6 },
        { "active_run", { .mode = HERO_ACTIVE, .since = 9, .heat = 1, .left = 0.6f, .rgb = { 255, 0, 160 }, .boost = -1, .nrun = 3, .turn = 0.4f,
                          .run = { { 255, 0, 160 }, { 255, 140, 0 }, { 80, 0, 255 } } }, 11.3 },
        { "done_c", { HERO_DONE, 2.9f, 1, 0, { 255, 200, 0 }, false, -1 }, 16.6 },
    };
    char name[64];
    for (unsigned i = 0; i < sizeof S / sizeof S[0]; i++) {
        hero_render(rgba, &S[i].h, S[i].t);
        snprintf(name, sizeof name, "hero_%02u_%s.rgba", i, S[i].name); put(dir, name, rgba, sizeof rgba);
        back_render(back, &S[i].h, S[i].t);
        snprintf(name, sizeof name, "back_%02u.rgba", i); put(dir, name, back, sizeof back);
        if (i == 6) { int n = pic_bc7(rgba, HERO_N, HERO_N, bc7, NULL); put(dir, "hero_06.bc7", bc7, sizeof bc7); printf("blocks encoded: %d\n", n); }
    }
    static uint8_t icon[256 * 256 * 4];
    pic_icon(icon, 256); put(dir, "icon.rgba", icon, sizeof icon);
    const uint8_t c[3] = { 255, 80, 0 }; uint8_t w[3]; float h, s, v;
    pic_dot(c, true, dot); put(dir, "dot_ring.bc7", dot, sizeof dot);
    pic_dot(c, false, dot); put(dir, "dot.bc7", dot, sizeof dot);
    pal_rgb(1, 5, w); static const uint8_t my[3][3] = { { 255, 120, 40 }, { 90, 200, 160 }, { 200, 60, 255 } }; pic_palette(rgba, 5, 1, 1, w, my, 3); put(dir, "palette.rgba", rgba, sizeof rgba);
    static const int vals[14] = { 3, 7, 0, 5, 9, 4, 2, 6, 11, 8, 0, 5, 7, 4 };
    memset(rgba, 0, sizeof rgba);
    pic_chart(rgba, vals, 14, 5.1f, 1.0f); put(dir, "chart.rgba", rgba, sizeof rgba);
    pic_chart(rgba, vals, 14, 5.1f, 0.5f); put(dir, "chart_half.rgba", rgba, sizeof rgba);
    int bad = 0;                                                   // colours there and back
    for (int hh = 0; hh < 360; hh += 7) for (int ss = 1; ss <= 10; ss += 3) {
        hsv_rgb((float)hh, ss / 10.0f, 1, w); rgb_hsv(w, &h, &s, &v);
        float dh = h - hh; if (dh > 180) dh -= 360; if (dh < -180) dh += 360;
        if (dh > 2.5f || dh < -2.5f || s - ss / 10.0f > 0.02f || ss / 10.0f - s > 0.02f) bad++;
    }
    hsv_rgb(0, 1, 1, w); if (w[0] != 255 || w[1] || w[2]) bad++;
    hsv_rgb(120, 1, 1, w); if (w[1] != 255 || w[0] || w[2]) bad++;
    hsv_rgb(240, 1, 1, w); if (w[2] != 255 || w[0] || w[1]) bad++;
    printf("colour round trips wrong: %d\n", bad);
    return bad != 0;
}
