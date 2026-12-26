/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* Small-canvas renderer (no full framebuffer). Draw text/lines into
 * an off-screen strip, then blit it in one DMA transfer. Pixels are stored
 * byte-swapped (the panel takes RGB565 big-endian). */
/* UI_SMALL: the screens' and the buttons' functions (panel.c, ui*.c, icons.c; never in the audio
 * path) are compiled for size (clang minsize, as -Oz). 2.7: the drums' SOUND page and the favourites
 * made the image overflow the flash (XIP); this gives it back with nothing taken out. */
#ifndef UI_SMALL
#if defined(__clang__)
#define UI_SMALL __attribute__((minsize))
#else
#define UI_SMALL
#endif
#endif
typedef struct {               /* proportional, see tools/gen_font.py */
    uint8_t h;
    uint8_t pad;               /* bitmap starts this many pixels left of the pen */
    uint8_t first, last;
    uint8_t sh;                /* 1: the bitmaps are another font's, drawn at 2x (L = S at 2x, no copy) */
    const uint8_t *adv;        /* advance per glyph */
    const uint8_t *bw;         /* bitmap width per glyph (starts FONT_PAD left of the pen) */
    const uint16_t *off;       /* byte offset of each glyph */
    const uint8_t *data;
    uint8_t bits;              /* SLOOP 2.6: 1 = 1 bit a pixel (a pixel font: glyph rows one after the other, high
                                * bit first, each glyph from a whole byte); 0 = 2 pixels a byte, alpha 0..15 */
    const uint8_t (*box)[4];   /* reskin: not 0: each glyph trimmed to its ink (x, y, w, h), bits (2, 4) of alpha a pixel */
} felucca_font_t;
#include "felucca_font.h"

#define CV_MAX (240u * 124u)      /* the graph strip is 240 x 124 */
static uint16_t cv_px[CV_MAX] __attribute__((section(".pool")));
static uint32_t cv_w, cv_h;
static int32_t cv_oy;            /* y offset for graph drawing */

#define RGB(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
static uint16_t pal_bg;                  /* SLOOP 2.7: the background, black unless a theme says (palette_set) */
#define C_BLACK pal_bg                   /* the background (and dark text on a light tile) */
static uint16_t pal_hi = 0xFFFFu;        /* the accent: white unless a theme says (palette_set) */
#define C_WHITE pal_hi               /* accent only: what is being touched / where we are */
/* The screen is five steps of one colour, darkest to brightest, plus white.
 * Palettes are picked in the HOME-hold menu (COLOR). */
typedef struct {
    const char *name;
    uint16_t c[5];
} palette_t;
static const palette_t PALETTES[] = {
    {"GREEN", {RGB(0, 40, 12), RGB(0, 84, 30), RGB(16, 140, 54), RGB(56, 200, 92), RGB(120, 255, 146)}},
    {"AMBER", {RGB(60, 26, 0), RGB(110, 50, 0), RGB(170, 82, 0), RGB(225, 120, 8), RGB(255, 166, 40)}},
    {"CYAN", {RGB(0, 30, 50), RGB(0, 62, 96), RGB(16, 112, 160), RGB(56, 172, 222), RGB(140, 222, 255)}},
    {"RED", {RGB(52, 8, 8), RGB(100, 18, 14), RGB(170, 36, 26), RGB(226, 64, 48), RGB(255, 112, 92)}},
    {"MONO", {RGB(40, 40, 40), RGB(80, 80, 80), RGB(130, 130, 130), RGB(186, 186, 186), RGB(226, 226, 226)}},
    {"LINEN", {RGB(228, 220, 208), RGB(146, 138, 124), RGB(110, 102, 90), RGB(76, 70, 60), RGB(40, 36, 30)}},
    {"FOG", {RGB(208, 212, 214), RGB(128, 134, 142), RGB(92, 98, 106), RGB(64, 70, 78), RGB(32, 34, 40)}},
    {"STONE", {RGB(60, 56, 52), RGB(124, 118, 110), RGB(172, 166, 156), RGB(200, 194, 184), RGB(240, 234, 226)}},
    {"MOSS", {RGB(42, 56, 50), RGB(104, 122, 114), RGB(152, 170, 160), RGB(188, 202, 192), RGB(234, 240, 232)}},
    {"INK", {RGB(40, 40, 40), RGB(108, 108, 108), RGB(156, 156, 156), RGB(196, 196, 196), RGB(240, 240, 240)}},
    {"AERO", {RGB(136, 184, 208), RGB(44, 94, 124), RGB(32, 80, 112), RGB(20, 64, 98), RGB(8, 40, 72)}},
    {"BRASS", {RGB(40, 40, 40), RGB(108, 108, 108), RGB(156, 156, 156), RGB(196, 196, 196), RGB(240, 240, 240)}},
    {"EMBER", {RGB(40, 40, 40), RGB(108, 108, 108), RGB(156, 156, 156), RGB(196, 196, 196), RGB(240, 240, 240)}},
    {"SAGE", {RGB(40, 40, 40), RGB(108, 108, 108), RGB(156, 156, 156), RGB(196, 196, 196), RGB(240, 240, 240)}},
    {"ICE", {RGB(40, 40, 40), RGB(108, 108, 108), RGB(156, 156, 156), RGB(196, 196, 196), RGB(240, 240, 240)}},
    {"PLUM", {RGB(40, 40, 40), RGB(108, 108, 108), RGB(156, 156, 156), RGB(196, 196, 196), RGB(240, 240, 240)}},
    {"DUSK", {RGB(40, 40, 40), RGB(108, 108, 108), RGB(156, 156, 156), RGB(196, 196, 196), RGB(240, 240, 240)}},
};
#define NPALETTES (sizeof(PALETTES) / sizeof(PALETTES[0]))
/* themes: the looks at the end of MENU > COLOR. Each sets the background, the greys, the tracks' colours, how round a
 * tile is, what a knob looks like and whether labels keep their lower case. LINEN stays first and new ones go last: a
 * saved COLOR is a number */
enum { KN_RING, KN_SLIDER, KN_DOT };
typedef struct {
    uint16_t bg, hi, g[4], trk[4];
    uint8_t r, knob, lower;                      /* lower: 0 capitals, 1 as written, 2 sentence case */
    uint8_t clean, card;                         /* clean: the pages pared down; card: its values on tiles */
    uint16_t red;
    uint8_t aero;                                /* sky behind everything, glass tiles, glossy buttons */
    uint16_t acc;                                /* the one accent of a monochrome look (0: none) */
} skin_t;
#define NSKIN 12u
static const skin_t SKINS[NSKIN] = {
    /* the quiet looks: sentence case, larger type, no repeated values, muted colours */
    {RGB(248, 244, 236), RGB(32, 28, 24), {RGB(236, 230, 220), RGB(206, 198, 184), RGB(110, 102, 90), RGB(64, 58, 50)},
     {RGB(94, 110, 84), RGB(154, 90, 66), RGB(140, 110, 56), RGB(82, 98, 122)}, 4, KN_RING, 2, 1, 0, RGB(180, 66, 54)},
    {RGB(232, 236, 236), RGB(24, 24, 28), {RGB(216, 220, 222), RGB(180, 186, 190), RGB(92, 98, 106), RGB(48, 52, 58)},
     {RGB(72, 104, 136), RGB(84, 116, 94), RGB(140, 106, 58), RGB(150, 86, 78)}, 5, KN_SLIDER, 2, 1, 1, RGB(176, 64, 60)},
    {RGB(32, 30, 28), RGB(250, 246, 240), {RGB(48, 45, 42), RGB(88, 84, 78), RGB(172, 166, 156), RGB(222, 216, 206)},
     {RGB(146, 166, 184), RGB(152, 174, 146), RGB(202, 178, 132), RGB(198, 146, 126)}, 6, KN_RING, 2, 1, 1, RGB(208, 96, 84)},
    {RGB(18, 26, 24), RGB(244, 248, 242), {RGB(32, 44, 40), RGB(68, 84, 78), RGB(152, 170, 160), RGB(212, 222, 212)},
     {RGB(140, 180, 160), RGB(188, 196, 142), RGB(208, 176, 136), RGB(146, 170, 190)}, 4, KN_SLIDER, 2, 1, 0, RGB(208, 104, 92)},
    {RGB(0, 0, 0), RGB(255, 255, 255), {RGB(28, 28, 28), RGB(76, 76, 76), RGB(156, 156, 156), RGB(220, 220, 220)},
     {RGB(208, 208, 208), RGB(208, 208, 208), RGB(208, 208, 208), RGB(208, 208, 208)}, 5, KN_DOT, 2, 1, 0, RGB(204, 88, 80)},
    {RGB(246, 252, 255), RGB(6, 36, 66), {RGB(206, 234, 246), RGB(124, 176, 204), RGB(28, 78, 110), RGB(14, 54, 86)},
     {RGB(0, 104, 196), RGB(36, 128, 20), RGB(196, 84, 0), RGB(0, 120, 136)}, 7, KN_SLIDER, 2, 1, 1, RGB(208, 36, 36), 1},
    /* INK with one accent: the knobs' dots, the values' bars, the selected track, the play head; DUSK: four faint ones */
    {RGB(0, 0, 0), RGB(255, 255, 255), {RGB(28, 28, 28), RGB(76, 76, 76), RGB(156, 156, 156), RGB(220, 220, 220)},
     {RGB(208, 208, 208), RGB(208, 208, 208), RGB(208, 208, 208), RGB(208, 208, 208)}, 5, KN_DOT, 2, 1, 0, RGB(204, 88, 80), 0, RGB(208, 168, 96)},
    {RGB(0, 0, 0), RGB(255, 255, 255), {RGB(28, 28, 28), RGB(76, 76, 76), RGB(156, 156, 156), RGB(220, 220, 220)},
     {RGB(208, 208, 208), RGB(208, 208, 208), RGB(208, 208, 208), RGB(208, 208, 208)}, 5, KN_DOT, 2, 1, 0, RGB(204, 88, 80), 0, RGB(212, 124, 84)},
    {RGB(0, 0, 0), RGB(255, 255, 255), {RGB(28, 28, 28), RGB(76, 76, 76), RGB(156, 156, 156), RGB(220, 220, 220)},
     {RGB(208, 208, 208), RGB(208, 208, 208), RGB(208, 208, 208), RGB(208, 208, 208)}, 5, KN_DOT, 2, 1, 0, RGB(204, 88, 80), 0, RGB(144, 184, 148)},
    {RGB(0, 0, 0), RGB(255, 255, 255), {RGB(28, 28, 28), RGB(76, 76, 76), RGB(156, 156, 156), RGB(220, 220, 220)},
     {RGB(208, 208, 208), RGB(208, 208, 208), RGB(208, 208, 208), RGB(208, 208, 208)}, 5, KN_DOT, 2, 1, 0, RGB(204, 88, 80), 0, RGB(132, 176, 212)},
    {RGB(0, 0, 0), RGB(255, 255, 255), {RGB(28, 28, 28), RGB(76, 76, 76), RGB(156, 156, 156), RGB(220, 220, 220)},
     {RGB(208, 208, 208), RGB(208, 208, 208), RGB(208, 208, 208), RGB(208, 208, 208)}, 5, KN_DOT, 2, 1, 0, RGB(204, 88, 80), 0, RGB(176, 152, 208)},
    {RGB(0, 0, 0), RGB(255, 255, 255), {RGB(28, 28, 28), RGB(76, 76, 76), RGB(156, 156, 156), RGB(220, 220, 220)},
     {RGB(164, 184, 204), RGB(170, 192, 168), RGB(208, 190, 156), RGB(204, 168, 156)}, 5, KN_DOT, 2, 1, 0, RGB(204, 88, 80)},
};
static const skin_t *skin = &SKINS[0];           /* (another palette: the first look's shapes) */
#define LOOK_ACC(c) (skin->acc ? skin->acc : (c))     /* the accent, or colour c in a look without one */
static uint16_t pal[5];
#define C_LINE pal[0]                /* 1 rules, separators */
#define C_DIM pal[1]                 /* 2 inactive, empty steps, units */
#define C_GRAY pal[2]                /* 3 labels */
#define C_AMB pal[3]                 /* 4 secondary text */
#define C_HI pal[4]                  /* 5 values, curves */

/* SLOOP 2.7: your own theme, made in the web editor (its Theme page): the five steps of the screen and the four
 * tracks' colours, with a name. MENU > COLOR shows it after MONO (theme_on: panel.c lights_word bit 30; the
 * palette number stays a built-in one, the one an older SLOOP shows). Kept in the settings object's side record
 * (project.c, storage.c st_side): an older SLOOP never reads it, and forgets it when it saves its settings. */
#define THEME_MAGIC 0x324D4854u                  /* "THM2" (2.7 beta 2: with the accent) */
#define THEME_MAGIC1 0x314D4854u                 /* "THM1": the first beta's, 36 bytes (its CRC where hi is now),
                                                  * taken with a white accent (black on a light background) */
typedef struct {
    uint32_t magic;
    char name[8];                                /* ASCII, 0-padded (not terminated when 8 long) */
    uint16_t c[5];                               /* the screen, faintest .. strongest (as a palette), RGB565 */
    uint16_t trk[4];                             /* the tracks' colours (knobs, tiles, meters), RGB565 */
    uint16_t bg;                                 /* the background, RGB565 (0 black: as before) */
    uint16_t hi;                                 /* the accent (what is touched, the cursor, the play head) */
    uint16_t rsv;                                /* 0 */
    uint32_t crc;                                /* CRC-32 (storage.c st_crc32) of the 36 bytes before it */
} theme_t;
_Static_assert(sizeof(theme_t) == 40u, "theme layout (the editor's Theme page writes these bytes)");
static theme_t theme;                            /* the theme there is (theme_valid: project.c theme_check passed) */
static uint8_t theme_valid, theme_on;
/* the tracks' colours: full, two thirds, one third (the built-in ones as they always were) */
static const uint16_t TE_COL_DEF[4] = {RGB(40, 124, 255), RGB(30, 204, 112), RGB(255, 198, 24), RGB(255, 98, 26)};
static const uint16_t TE_MID_DEF[4] = {RGB(26, 82, 170), RGB(20, 136, 76), RGB(170, 132, 16), RGB(170, 66, 18)};
static const uint16_t TE_DIM_DEF[4] = {RGB(14, 40, 86), RGB(10, 66, 38), RGB(86, 66, 8), RGB(86, 32, 8)};
static uint16_t TE_COL[4] = {RGB(40, 124, 255), RGB(30, 204, 112), RGB(255, 198, 24), RGB(255, 98, 26)};
static uint16_t TE_MID[4] = {RGB(26, 82, 170), RGB(20, 136, 76), RGB(170, 132, 16), RGB(170, 66, 18)};
static uint16_t TE_DIM[4] = {RGB(14, 40, 86), RGB(10, 66, 38), RGB(86, 66, 8), RGB(86, 32, 8)};
static uint16_t rgb565_scale(uint32_t c, uint32_t num, uint32_t den)
{
    uint32_t r = ((c >> 11) & 31u) * num / den, g = ((c >> 5) & 63u) * num / den, b = (c & 31u) * num / den;
    return (uint16_t)(r << 11 | g << 5 | b);
}
static uint32_t st_crc32(const void *p, uint32_t n);   /* storage.c (zlib CRC-32, as the editor's) */
/* a channel of an RGB565 colour on 0..255 (as the editor reads it: x * 8, x * 4, x * 8) */
static int32_t rgb565_ch(uint32_t c, uint32_t k)
{
    return k == 0u ? (int32_t)((c >> 11) & 31u) * 8 : k == 1u ? (int32_t)((c >> 5) & 63u) * 4 : (int32_t)(c & 31u) * 8;
}
/* one colour stands out from the background: one channel 96 or more apart */
static int theme_apart(uint32_t c, uint32_t bg)
{
    uint32_t k;
    for (k = 0; k < 3u; k++) {
        int32_t d = rgb565_ch(c, k) - rgb565_ch(bg, k);
        if (d >= 96 || d <= -96)
            return 1;
    }
    return 0;
}
/* a theme as the editor sends it and flash keeps it: its magic, its CRC, a name of printable ASCII, and the strongest
 * step and the accent standing out from the background (a screen whose values or menu cursor cannot be seen would hide
 * the way back to COLOR). A first-beta THM1 (36 bytes) is turned into a THM2 in *t */
static int theme_check(theme_t *t)
{
    uint32_t k;
    if (t->magic == THEME_MAGIC1) {
        if (((uint32_t)t->hi | (uint32_t)t->rsv << 16) != st_crc32(t, 32u))
            return 0;
        t->hi = theme_apart(0xFFFFu, t->bg) ? 0xFFFFu : 0u;
        t->rsv = 0;
        t->magic = THEME_MAGIC;
        t->crc = st_crc32(t, __builtin_offsetof(theme_t, crc));
    }
    if (t->magic != THEME_MAGIC || t->crc != st_crc32(t, __builtin_offsetof(theme_t, crc)))
        return 0;
    for (k = 0; k < sizeof t->name; k++)
        if (t->name[k] && (t->name[k] < 0x20 || t->name[k] > 0x7E))
            return 0;
    return theme_apart(t->c[4], t->bg) && theme_apart(t->hi, t->bg);
}
/* colour c at a / n over the background (antialiased text and icons) */
static uint16_t rgb565_over(uint32_t c, uint32_t a, uint32_t n)
{
    uint32_t b = pal_bg, r, g, bl;
    r = (((b >> 11) & 31u) * (n - a) + ((c >> 11) & 31u) * a) / n;
    g = (((b >> 5) & 63u) * (n - a) + ((c >> 5) & 63u) * a) / n;
    bl = ((b & 31u) * (n - a) + (c & 31u) * a) / n;
    return (uint16_t)(r << 11 | g << 5 | bl);
}
static int theme_shown(void) { return theme_on && theme_valid; }
/* (2.7) the greys of the TE-style pages (tiles, empty steps, labels, secondary text) are drawn for black: on a theme's
 * background, each the same share of the way from it toward white (a dark one) or black (a light one). On black: as
 * ever. te_gray() does it for any grey */
static const uint16_t TE_G_DEF[4] = {RGB(26, 26, 30), RGB(54, 54, 60), RGB(118, 118, 126), RGB(196, 196, 204)};
static uint16_t te_g[4] = {RGB(26, 26, 30), RGB(54, 54, 60), RGB(118, 118, 126), RGB(196, 196, 204)};
#define TE_G1 te_g[0]                    /* tiles */
#define TE_G2 te_g[1]                    /* empty steps, dial tracks */
#define TE_G3 te_g[2]                    /* labels */
#define TE_G4 te_g[3]                    /* secondary text */
static uint16_t te_gray(uint32_t c)
{
    uint32_t bg = pal_bg, k, out = 0;
    static const uint8_t SH[3] = {11, 5, 0}, MX[3] = {31, 63, 31};
    int light;
    if (!bg)
        return (uint16_t)c;
    light = ((bg >> 11) & 31u) * 2u * 299u + ((bg >> 5) & 63u) * 587u + (bg & 31u) * 2u * 114u > 31500u;
    for (k = 0; k < 3u; k++) {
        int32_t m = MX[k], b = (int32_t)((bg >> SH[k]) & (uint32_t)m), x = (int32_t)((c >> SH[k]) & (uint32_t)m);
        out |= (uint32_t)(b + ((light ? 0 : m) - b) * x / m) << SH[k];
    }
    return (uint16_t)out;
}

static void palette_set(uint32_t i)              /* built-in palette i, or the theme when it is chosen (2.7) */
{
    uint32_t k;
    int cu = theme_shown();
    for (k = 0; k < 5u; k++)
        pal[k] = cu ? theme.c[k] : PALETTES[i % NPALETTES].c[k];
    pal_bg = cu ? theme.bg : 0u;
    pal_hi = cu ? theme.hi : 0xFFFFu;
    skin = &SKINS[0];
    for (k = 0; k < 4u; k++)
        te_g[k] = te_gray(TE_G_DEF[k]);
    for (k = 0; k < 4u; k++) {
        TE_COL[k] = cu ? theme.trk[k] : TE_COL_DEF[k];
        TE_MID[k] = cu ? rgb565_scale(theme.trk[k], 2u, 3u) : TE_MID_DEF[k];
        TE_DIM[k] = cu ? rgb565_scale(theme.trk[k], 1u, 3u) : TE_DIM_DEF[k];
    }
    if (!cu && i % NPALETTES >= NPALETTES - NSKIN) {
        skin = &SKINS[i % NPALETTES - (NPALETTES - NSKIN)];
        pal_bg = skin->bg;
        pal_hi = skin->hi;
        for (k = 0; k < 4u; k++) {
            te_g[k] = skin->g[k];
            TE_COL[k] = skin->trk[k];
            TE_MID[k] = rgb565_over(skin->trk[k], 5u, 8u);
            TE_DIM[k] = rgb565_over(skin->trk[k], 3u, 10u);
        }
    }
}

static inline uint16_t swap16(uint32_t c) { return (uint16_t)(((c >> 8) & 0xFFu) | ((c & 0xFFu) << 8)); }

/* the aero look's picture at screen x, y: a pale blue to sea-green fall with two wide sweeps of light, each bright at its
 * upper edge and fading down; 2 x 2 dither (5 and 6 bits would band) */
static uint32_t cv_sx, cv_sy;                    /* where the canvas goes on the screen (cv_at) */
static uint8_t cv_placed, cv_sky;                /* cv_sky: this canvas has the sky behind it. One begun without cv_at
                                                  * (the start, rescue, update and crash screens) keeps a plain one */
static void cv_at(uint32_t x, uint32_t y) { cv_sx = x, cv_sy = y, cv_placed = skin->aero; }
static uint16_t sky(int32_t x, int32_t y)
{
    static const uint8_t ST[3][3] = {{128, 178, 206}, {204, 226, 236}, {158, 200, 206}};
    static const uint8_t DI[4] = {0, 4, 6, 2};
    int32_t k = y >= 130, a = k ? y - 130 : y, n = k ? 110 : 130, i, v, w[2], out = 0, d = DI[(y & 1) * 2 + (x & 1)];
    w[0] = y - 34 - (x - 270) * (x - 270) / 620;          /* below each sweep's edge */
    w[1] = y - 226 + (x + 30) * (x + 30) / 760;
    for (i = 0; i < 2; i++)
        w[i] = w[i] < 0 || w[i] >= 96 ? 0 : (w[i] < 3 ? w[i] + 1 : 4) * (96 - w[i]) * (i ? 5 : 6) / 16;
    for (i = 0; i < 3; i++) {
        v = ST[k][i] + (ST[k + 1][i] - ST[k][i]) * a / n;
        v += (255 - v) * w[0] / 256;
        v += (255 - v) * w[1] / 256 + (i == 1 ? d / 2 : d);
        v = v > 255 ? 255 : v;
        out = i == 1 ? out << 6 | v >> 2 : out << 5 | v >> 3;
    }
    return (uint16_t)out;
}

static void cv_begin(uint32_t w, uint32_t h, uint16_t bg)
{
    uint32_t i, n;
    if (w * h > CV_MAX)
        h = CV_MAX / w;
    lcd_sync();                     /* the last blit may still read cv_px */
    cv_w = w;
    cv_h = h;
    n = w * h;
    cv_sky = cv_placed, cv_placed = 0;
    for (i = 0; i < n; i++)
        cv_px[i] = swap16(cv_sky && bg == pal_bg ? sky((int32_t)(cv_sx + i % w), (int32_t)(cv_sy + i / w)) : bg);
}

static void cv_blit(uint32_t x, uint32_t y) { lcd_blit(x, y, cv_w, cv_h, cv_px); }
static void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t c);
/* the background over a part of the screen (between canvases: it uses the canvas) */
static void bg_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    uint32_t n;
    if (!skin->aero) {
        lcd_fill(x, y, w, h, pal_bg);
        return;
    }
    for (; h; y += n, h -= n) {
        n = h > 120u ? 120u : h;
        cv_at(x, y);
        cv_begin(w, n, pal_bg);
        cv_blit(x, y);
    }
}

/* canvas rows r0 .. cv_h-1 only, to screen row y + r0 */
static void cv_blit_from(uint32_t x, uint32_t y, uint32_t r0)
{
    if (r0 < cv_h)
        lcd_blit(x, y + r0, cv_w, cv_h - r0, cv_px + r0 * cv_w);
}

static inline void cv_pset(int32_t x, int32_t y, uint16_t c)
{
    y += cv_oy;
    if ((uint32_t)x < cv_w && (uint32_t)y < cv_h)
        cv_px[(uint32_t)y * cv_w + (uint32_t)x] = swap16(c);
}

static void cv_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    int32_t x1 = x + w, y1 = y + h + cv_oy, i;
    uint16_t sc = swap16(c);
    y += cv_oy;                             /* clipped once, then filled row by row */
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x1 > (int32_t)cv_w)
        x1 = (int32_t)cv_w;
    if (y1 > (int32_t)cv_h)
        y1 = (int32_t)cv_h;
    for (; y < y1; y++)
        for (i = x; i < x1; i++)
            cv_px[(uint32_t)y * cv_w + (uint32_t)i] =
                cv_sky && c == pal_bg ? swap16(sky((int32_t)cv_sx + i, (int32_t)cv_sy + y)) : sc;
}

/* b with c at a / 16 over it */
static uint32_t rgb565_mix(uint32_t b, uint32_t c, uint32_t a)
{
    return ((((b >> 11) & 31u) * (16u - a) + ((c >> 11) & 31u) * a) >> 4) << 11 |
           ((((b >> 5) & 63u) * (16u - a) + ((c >> 5) & 63u) * a) >> 4) << 5 |
           (((b & 31u) * (16u - a) + (c & 31u) * a) >> 4);
}
/* colour c at a / 16 over the pixel that is there */
static void cv_mix(int32_t x, int32_t y, uint32_t c, uint32_t a)
{
    uint32_t i;
    y += cv_oy;
    if ((uint32_t)x >= cv_w || (uint32_t)y >= cv_h || !a)
        return;
    i = (uint32_t)y * cv_w + (uint32_t)x;
    if (a < 16u)
        c = rgb565_mix(swap16(cv_px[i]), c, a);
    cv_px[i] = swap16(c);
}
static uint32_t gfx_isqrt(uint32_t v)
{
    uint32_t r = 0, b = 1u << 30;
    while (b > v)
        b >>= 2;
    for (; b; b >>= 2)
        if (v >= r + b) {
            v -= r + b;
            r = (r >> 1) + b;
        } else {
            r >>= 1;
        }
    return r;
}
/* a rectangle with round, smooth corners */
static void cv_rrect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint16_t c)
{
    int32_t i, j, m = (w < h ? w : h) / 2;
    if (r > m)
        r = m;
    if (skin->aero && (h >= 8 || (cv_sky && c == pal_bg))) { /* glass (the tile grey: what is behind shows), the sky or a glossy button */
        int32_t glass = c == te_g[0];
        for (j = 0; j < h; j++) {
            int32_t top = j < h / 2, g = top ? 6 - j * 6 / h : (j - h / 2) * 4 / h;
            uint32_t rc = glass ? 0xFFFFu : rgb565_mix(c, 0xFFFFu, (uint32_t)g);
            for (i = 0; i < w; i++) {
                int32_t ex = i < w - 1 - i ? i : w - 1 - i, ey = j < h - 1 - j ? j : h - 1 - j, a = 16;
                if (ex < r && ey < r) {
                    int32_t dx = (r - ex) * 16 - 8, dy = (r - ey) * 16 - 8;
                    a = r * 16 + 8 - (int32_t)gfx_isqrt((uint32_t)(dx * dx + dy * dy));
                    a = a < 0 ? 0 : a > 16 ? 16 : a;
                }
                if (glass)
                    a = a * (!ex || !ey ? 14 : top ? 10 : 7) / 16;
                if (cv_sky && c == pal_bg)
                    rc = sky((int32_t)cv_sx + x + i, (int32_t)cv_sy + cv_oy + y + j);
                cv_mix(x + i, y + j, rc, (uint32_t)a);
            }
        }
        return;
    }
    if (r < 1) {
        cv_rect(x, y, w, h, c);
        return;
    }
    cv_rect(x + r, y, w - 2 * r, h, c);
    cv_rect(x, y + r, r, h - 2 * r, c);
    cv_rect(x + w - r, y + r, r, h - 2 * r, c);
    for (j = 0; j < r; j++)
        for (i = 0; i < r; i++) {
            int32_t dx = (r - i) * 16 - 8, dy = (r - j) * 16 - 8;
            int32_t a = r * 16 + 8 - (int32_t)gfx_isqrt((uint32_t)(dx * dx + dy * dy));
            a = a < 0 ? 0 : a > 16 ? 16 : a;
            cv_mix(x + i, y + j, c, (uint32_t)a), cv_mix(x + w - 1 - i, y + j, c, (uint32_t)a);
            cv_mix(x + i, y + h - 1 - j, c, (uint32_t)a), cv_mix(x + w - 1 - i, y + h - 1 - j, c, (uint32_t)a);
        }
}
#define cv_tile(x, y, w, h, c) cv_rrect(x, y, w, h, skin->r, c)
/* a frame t thick round a rounded area of colour in */
static void cv_frame(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, int32_t t, uint16_t c, uint16_t in)
{
    cv_rrect(x, y, w, h, r, c);
    if (skin->aero)
        cv_rrect(x + t, y + t, w - 2 * t, h - 2 * t, r - t, pal_bg);
    cv_rrect(x + t, y + t, w - 2 * t, h - 2 * t, r - t, in);
}

static void cv_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c)
{
    int32_t dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int32_t dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int32_t err = dx + dy, guard = 2000;
    while (guard--) {                       /* bounded: a line is never longer than 480 px */
        int32_t e2 = 2 * err;               /* both tests use the same error value */
        cv_pset(x0, y0, c);
        if (x0 == x1 && y0 == y1)
            break;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

/* glyph index of a character: the screen shows capitals only (SLOOP 2.6: bold capitals read better on the
 * small screen), so lower case folds to upper case, Latin-1 too (\xfc -> \xdc; not the division sign, nor sharp
 * s and y diaeresis, which have none); anything missing (and C1 controls) draws as '?' */
static uint32_t glyph(const felucca_font_t *f, uint32_t ch)
{
    if (ch == 0xDCu || ch == 0xFCu)                    /* (HUGELTON: no umlaut in this font's range) */
        ch = 'U';
    if ((ch >= 'a' && ch <= 'z' && !(skin->lower && f->last >= 'z')) || (ch >= 0xE0u && ch <= 0xFEu && ch != 0xF7u))
        ch -= 32u;
    if (ch < f->first || ch > f->last || (ch >= 127u && ch < 160u))
        ch = '?';
    return ch - f->first;
}

/* sentence case (skin->lower 2): "LOFI FLUTE" as "Lofi Flute", "THEN REC ON THE 1" as "Then rec on the 1"; short names
 * with a figure (FM6, C3), known initials and what is already mixed or a unit (dB, ms) stay */
#define CASE_MAX 64u
static const char *cased(const felucca_font_t *f, const char *s, char *d)
{
    static const char *const KEEP[] = {"BPM", "LFO", "FX", "MIDI", "USB", "CPU", "FM", "PWM", "EP", "OK", "CC"};
    uint32_t n = 0, i, j, k, words = 0, up = 0, lo = 0, w = 0;
    if (skin->lower != 2u || f->last < 'z')
        return s;
    for (; s[n] && n < CASE_MAX - 1u; n++) {
        up += s[n] >= 'A' && s[n] <= 'Z';
        lo += s[n] >= 'a' && s[n] <= 'z';
        words += s[n] != ' ' && (!n || s[n - 1u] == ' ');
        d[n] = s[n];
    }
    d[n] = 0;
    if ((up && lo && n < 4u) || (!up && (n == 1u || (n == 2u && (d[1] == 's' || d[1] == 't')))))
        return d;                                       /* dB; s, ms, ct, st */
#define AL(c) (((c) >= 'A' && (c) <= 'Z') || ((c) >= 'a' && (c) <= 'z') || ((c) >= '0' && (c) <= '9'))
    for (i = 0; i < n; i = j + 1u) {
        uint32_t dig = 0, keep = 0;
        for (j = i; j < n && AL(d[j]); j++)
            dig += d[j] <= '9';
        if (j == i)
            continue;
        for (k = 0; k < sizeof KEEP / sizeof KEEP[0]; k++) {
            uint32_t q = 0;
            while (KEEP[k][q] && q < j - i && (d[i + q] & 0xDF) == KEEP[k][q])
                q++;
            keep |= !KEEP[k][q] && q == j - i;
        }
        for (k = i; k < j; k++) {
            int cap = keep || (dig && j - i <= 3u) || (k == i && (words <= 2u || !w));
            if (dig && k == i && (d[k] | 0x20) == 'x')
                cap = 0;                                /* x2: times two */
            if (d[k] > '9')
                d[k] = (char)(cap ? d[k] & 0xDF : d[k] | 0x20);
        }
        w++;
    }
#undef AL
    return d;
}

/* text, alpha-blended onto the background with colour c; returns the end x */
static int32_t cv_text(int32_t x, int32_t y, const felucca_font_t *f, const char *s, uint16_t c)
{
    char cs[CASE_MAX];
    for (s = cased(f, s, cs); *s; s++) {
        uint32_t gi = glyph(f, (uint8_t)*s), gx, gy, w, bpr;
        const uint8_t *gd;
        if (f->box) {
            const uint8_t *q = f->box[gi];
            uint32_t i = 0, m = (1u << f->bits) - 1u;
            gd = f->data + f->off[gi];
            for (gy = 0; gy < q[3]; gy++)
                for (gx = 0; gx < q[2]; gx++, i += f->bits)
                    cv_mix(x - f->pad + q[0] + (int32_t)gx, y + q[1] + (int32_t)gy, c,
                           ((gd[i >> 3] >> (8u - f->bits - (i & 7u))) & m) * 16u / m);
            x += f->adv[gi];
            continue;
        }
        w = f->bw[gi];
        gd = f->data + f->off[gi];
        if (f->bits == 1u) {                           /* on / off pixels: full colour where a bit is set */
            uint32_t sw = w >> f->sh;
            for (gy = 0; gy < f->h; gy++)
                for (gx = 0; gx < w; gx++) {
                    uint32_t i = (gy >> f->sh) * sw + (gx >> f->sh);
                    if ((gd[i >> 3] >> (7u - (i & 7u))) & 1u)
                        cv_pset(x - f->pad + (int32_t)gx, y + (int32_t)gy, c);
                }
            x += f->adv[gi];
            continue;
        }
        bpr = ((w >> f->sh) + 1u) / 2u;
        for (gy = 0; gy < f->h; gy++)
            for (gx = 0; gx < w; gx++) {
                uint32_t sx = gx >> f->sh, v = gd[(gy >> f->sh) * bpr + sx / 2u];
                v = (sx & 1u) ? (v & 15u) : (v >> 4);
                if (v)
                    cv_mix(x - f->pad + (int32_t)gx, y + (int32_t)gy, c, v + (v >> 3));
            }
        x += f->adv[gi];
    }
    return x;
}

static int32_t text_w(const felucca_font_t *f, const char *s)
{
    int32_t w = 0;
    char cs[CASE_MAX];
    for (s = cased(f, s, cs); *s; s++)
        w += f->adv[glyph(f, (uint8_t)*s)];
    return w;
}

/* one-shot: text in a box, cleared to black, blitted */
static void draw_text_box(uint32_t x, uint32_t y, uint32_t w, const felucca_font_t *f, const char *s,
                          uint16_t c, int align)
{
    int32_t tw = text_w(f, s), tx = 0;
    cv_begin(w, f->h, C_BLACK);
    if (align == 1)
        tx = ((int32_t)w - tw) / 2;
    else if (align == 2)
        tx = (int32_t)w - tw;
    cv_text(tx, 0, f, s, c);
    cv_blit(x, y);
    lcd_sync();                     /* one-shots (boot, crash, UBOOT, update) finish here */
}
