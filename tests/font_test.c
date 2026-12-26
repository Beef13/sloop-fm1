/* SPDX-License-Identifier: GPL-3.0-only */
/* The screen font (gfx.c cv_text, tools/gen_font.py): Inter, anti-aliased, trimmed boxes. Checked: every printable
 * character draws ink inside its cell and nothing else on the canvas, in both sizes; characters the font lacks draw as
 * '?'; the digits are equally wide (a value does not jump as it turns); text off every edge stays in the canvas; the
 * data size. Exit status: the number of failed checks. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static void lcd_sync(void) {}
static void lcd_blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *p) { (void)x; (void)y; (void)w; (void)h; (void)p; }
#define __attribute__(x)         /* (as tests/hostsim.c) */
#include "../firmware/src/gfx.c"
static int bad;
static void check(int ok, const char *what) { printf("font: %-70s %s\n", what, ok ? "ok" : "FAIL"); bad += !ok; }
static uint32_t ink(int32_t x0, int32_t x1)            /* pixels drawn in columns x0..x1-1 */
{
    uint32_t n = 0;
    int32_t x, y;
    for (y = 0; y < (int32_t)cv_h; y++)
        for (x = x0; x < x1; x++)
            n += cv_px[(uint32_t)y * cv_w + (uint32_t)x] != 0;
    return n;
}
static void draw(const felucca_font_t *f, uint32_t c)  /* one character at x 20 of a canvas as high as the font */
{
    char s[2] = {(char)c, 0};
    cv_begin(80, f->h, 0);
    cv_text(20, 0, f, s, 0xFFFFu);
}
static void font(const felucca_font_t *f, const char *name)
{
    uint32_t c, empty = 0, out = 0, odd = 0, lost = 0, q, i;
    char w[80];
    for (c = 32; c < 127u; c++) {
        uint32_t adv = f->adv[glyph(f, c)];
        draw(f, c);
        empty += (ink(0, 80) == 0) != (c == ' ');
        out += ink(0, 20 - f->pad) + ink(20 + (int32_t)adv + f->pad, 80);
        odd += c >= '0' && c <= '9' && adv != f->adv[glyph(f, '0')];
        for (i = 0; i < 4u; i++) {                     /* half off each edge: the rows around the canvas stay as they were */
            static const int32_t XY[4][2] = {{-6, 2}, {74, 2}, {20, -9}, {20, 14}};
            char s[2] = {(char)c, 0};
            cv_begin(80, 20, 0);
            cv_px[80 * 20] = 0x1234u;
            cv_text(XY[i][0], XY[i][1], f, s, 0xFFFFu);
            lost += cv_px[80 * 20] != 0x1234u;
        }
    }
    draw(f, '?');
    q = ink(0, 80);
    snprintf(w, sizeof w, "%s: every character draws, a space does not", name), check(!empty, w);
    snprintf(w, sizeof w, "%s: each inside its own width", name), check(!out, w);
    snprintf(w, sizeof w, "%s: the ten digits are equally wide", name), check(!odd, w);
    snprintf(w, sizeof w, "%s: off an edge it stays in the canvas", name), check(!lost, w);
    for (c = 127, i = 0; c < 256u; c++) {
        uint32_t g = glyph(f, c);
        i += g > (uint32_t)(f->last - f->first);
    }
    draw(f, 0xB0u);
    snprintf(w, sizeof w, "%s: a character it lacks draws as '?'", name), check(!i && ink(0, 80) == q, w);
}
int main(void)
{
    char d[CASE_MAX];
    font(&FONT_S, "S");
    font(&FONT_L, "L");
    check(!strcmp(cased(&FONT_S, "LOFI FLUTE", d), "Lofi Flute") && !strcmp(cased(&FONT_S, "101 BPM", d), "101 BPM") &&
          !strcmp(cased(&FONT_S, "dB", d), "dB"), "sentence case: names; BPM and dB as they are");
    check(sizeof FONT_S_DATA + sizeof FONT_L_DATA < 9000u, "the bitmaps of both sizes: under 9000 bytes");
    printf("%s\n", bad ? "FONT TEST FAILED" : "font test passed");
    return bad;
}
