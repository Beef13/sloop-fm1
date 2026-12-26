/* SPDX-License-Identifier: GPL-3.0-only */
/* The holidays' looks (gfx.c scene_tick): the moving specks only ever change bare background, taking them away leaves
 * the page exactly as it was drawn, and what they send to the display stays small: a full screen takes 77 ms at 12 MHz,
 * and the panel is read once a frame. With a directory: the frames as PPM, 64 ms each. */
#define UI_PAGES_HARNESS_ONLY
#include "ui_pages_test.c"

static uint16_t page_px[240 * 240];
static void bare_page(void)
{
    uint32_t i;
    for (i = 0; i < NSPECK; i++)
        sc_p[i].okind = 0;
    ui.force = 1;
    ui_draw_page();
    memcpy(page_px, screen, sizeof screen);
}
static void specks(const char *what, uint32_t ticks)
{
    static uint16_t kept[240 * 240];
    uint32_t i, k, lost = 0, over = 0, left = 0, moved = 0, worst = 0, sum = 0;
    char m[96];
    bare_page();
    for (k = 0; k < ticks; k++) {
        uint32_t us;
        fm1_ms += 64, sc_drew = 0, blits = blit_px = 0;
        scene_tick(fm1_ms);
        us = blit_px * 16u / 12u + blits * 20u;          /* 12 MHz; a window's eleven bytes and their waits: 20 us */
        sum += us, worst = us > worst ? us : worst;
        for (i = 0; i < 240u * 240u; i++)
            if (screen[i] != page_px[i]) {
                moved++;
                over += swap16(page_px[i]) != sky((int32_t)(i % 240u), (int32_t)(i / 240u));
            }
    }
    ui.force = 1;                                    /* the page drawn again with the specks out: they stay */
    memcpy(kept, screen, sizeof kept);
    ui_draw_page();
    for (i = 0; i < 240u * 240u; i++)
        lost += kept[i] != page_px[i] && screen[i] == page_px[i];
    for (i = 0; i < NSPECK; i++)
        sc_p[i].lv = 0, sc_show(&sc_p[i]);
    for (i = 0; i < 240u * 240u; i++)
        left += screen[i] != page_px[i];
    snprintf(m, sizeof m, "%s, %s: only bare background changes, nothing is left", PALETTES[settings.palette].name, what);
    check(moved && !over && !left, m);
    if (over || left || !moved)
        printf("   over %u left %u moved %u\n", over, left, moved);
    snprintf(m, sizeof m, "%s, %s: a page drawn again keeps them (no blinking)", PALETTES[settings.palette].name, what);
    check(!lost, m);
    if (lost) printf("   lost %u\n", lost);
    snprintf(m, sizeof m, "%s, %s: display %u us a tick, worst %u (3000 at most)", PALETTES[settings.palette].name, what, sum / ticks, worst);
    check(worst <= 3000u, m);
}
static void film(const char *what, uint32_t n)
{
    char b[64];
    uint32_t k;
    for (k = 0; k < n * 4u; k++) {
        frame();
        if (k % 4u == 3u) {
            snprintf(b, sizeof b, "%s-%u-%03u", what, (unsigned)settings.palette, k / 4u);
            ppm(b);
        }
    }
}
int main(int argc, char **argv)
{
    uint32_t i, j, l, first = NPALETTES;
    outdir = argc > 1 ? argv[1] : 0;
    panel = PANEL_DEFAULT;
    layers_init();
    host_tracks_init();
    for (i = 0; i < NPART; i++) { set_engine_of(&trk[i], TRK_DEF[i][0]); apply_preset_to(&trk[i], TRK_DEF[i][1]); trk[i].engine = trk[i].eng_req; }
    TDRUM->p[P_E0] = DRUM_DEFAULT_KIT;
    for (j = 0; j < 16u; j++) {
        dstep_set(&TDRUM->dstep[j], 4, j % 4u ? LV_SOFT : LV_NORM, 0);
        if (j % 4u == 0) dstep_set(&TDRUM->dstep[j], j % 8u ? 2 : 0, LV_HARD, 0);
        if (j % 3u == 0) { trk[0].step[j].n = 1; trk[0].step[j].note[0] = 36; trk[0].step[j].time = ST_NOTE; }
        if (j % 4u == 0) { trk[1].step[j].n = 1; trk[1].step[j].note[0] = 60; trk[1].step[j].time = ST_NOTE; }
    }
    for (l = NPALETTES - NSKIN; l < NPALETTES; l++)
        if (SKINS[l - (NPALETTES - NSKIN)].aero > 1u && l < first)
            first = l;
    for (l = first; l < NPALETTES; l++) {
        settings.palette = (uint8_t)l;
        palette_set(l);
        song.sel = 1; go_home(); ui.force = 1; frames(3);
        specks("TRACKS", 1500);
        for (i = 0, j = 0; i < 24u * 26u; i++) {
            uint32_t n = (40u + 36u + 5u + i / 24u) * 240u + 5u + i % 24u, e = i % 24u, y = i / 24u;
            j += e > 5u && e < 18u && y > 5u && y < 20u && (sc_mask[n >> 5] >> (n & 31u) & 1u);
        }
        check(!j, "the number on the selected track's tile is not taken for background");
        if (outdir) { transport_req = 1; film("tracks", 150); transport_req = 1; frames(3); }
        song.sel = TRK_DRUM; studio_open(SC_DRUM); ui.force = 1; frames(3);
        specks("DRUMS", 1500);
        song.sel = 0; ui.home = 0; ui.page = 0; ui.force = 1; frames(3);
        specks("a sound page", 1500);
        if (outdir) film("edit", 150);
        ui.menu = 1; ui.force = 1; frames(3);
        specks("MENU", 1500);
        ui.menu = 0; ui.force = 1; frames(3);
    }
    palette_set(4), settings.palette = 4;
    ui.force = 1; frames(3);
    bare_page();
    for (i = 0; i < 200u; i++) fm1_ms += 64, sc_drew = 0, scene_tick(fm1_ms);
    check(!memcmp(screen, page_px, sizeof screen), "MONO: nothing moves");
    printf(fails ? "scene: %d FAILED\n" : "scene: PASS\n", fails);
    return fails != 0;
}
