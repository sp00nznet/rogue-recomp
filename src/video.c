/*
 * video.c - an IBM Color/Graphics Adapter.
 *
 * Rogue writes its map straight into the text buffer at B800 (waiting for
 * the retrace bit at 3DAh first, as CGA code must to avoid snow) and shows
 * its title, ROGUE.PIC, a BSAVE image of the 320x200 four-colour mode, by
 * reading it into B800 as well. So the adapter is plain memory plus the few
 * registers that change what the monitor shows: the mode control register
 * (3D8h), the colour select register (3D9h), and the 6845's cursor and start
 * address (3D4h/3D5h).
 *
 * Output: text at 8x8 per cell (640x200, or 320x200 in 40 columns), graphics
 * at their own size. The host shows every frame at 4:3, as the monitor did.
 */
#include "machine.h"
#include "recomp16/platform/font8x8.h"

static int mode = 3;
static uint8_t crtc[18], crtc_i;
static uint8_t mode_reg = 0x29, color_sel = 0x30;

/* the 16 CGA colours, with the monitor's dark yellow turned brown */
static const uint32_t cga_rgb[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF };

int video_mode(void) { return mode; }
int video_cols(void) { return (mode <= 1) ? 40 : 80; }

void video_set_mode(int m)
{
    static const uint8_t mreg[8] = { 0x2C, 0x28, 0x2D, 0x29, 0x2A, 0x2E, 0x1E, 0x29 };
    uint8_t *bda = g_cpu.mem + 0x400;
    mode = m & 0x7F;
    if (mode > 7) mode = 3;
    mode_reg = mreg[mode];
    color_sel = mode == 6 ? 0x3F : 0x30;
    if (!(m & 0x80)) {
        uint8_t *v = g_cpu.mem + 0xB8000;
        if (mode <= 3) for (int i = 0; i < 0x2000; i++) { v[i * 2] = ' '; v[i * 2 + 1] = 7; }
        else memset(v, 0, 0x4000);
    }
    memset(crtc, 0, sizeof crtc);
    crtc[0x0A] = 6; crtc[0x0B] = 7;                    /* the BIOS cursor: two lines at the bottom */
    bda[0x49] = (uint8_t)mode;
    bda[0x4A] = (uint8_t)video_cols(); bda[0x4B] = 0;
    { uint16_t ps = mode <= 1 ? 2048 : mode <= 3 ? 4096 : 16384; bda[0x4C] = (uint8_t)ps; bda[0x4D] = (uint8_t)(ps >> 8); }
    memset(bda + 0x4E, 0, 2 + 16);                     /* page start, cursor positions */
    bda[0x60] = 7; bda[0x61] = 6; bda[0x62] = 0;
    bda[0x65] = mode_reg; bda[0x66] = color_sel;
}

void video_init(void) { video_set_mode(3); }

/* ---- ports 3D4-3DA --------------------------------------------------------- */

/* 60 Hz, the last ~8% of each frame in vertical retrace; the horizontal
 * retrace bit flips on every read, so a loop that waits for it moves on. */
static uint8_t status(void)
{
    static uint8_t de;
    uint64_t ph = emu_us() % 16667;
    de ^= 1;
    return (uint8_t)(((ph >= 15400) ? 0x09 : de) | 0xF0);
}

int video_port_in(uint16_t port, uint8_t *v)
{
    switch (port) {
    case 0x3D4: *v = crtc_i; return 1;
    case 0x3D5: *v = crtc_i < sizeof crtc ? crtc[crtc_i] : 0; return 1;
    case 0x3DA: *v = status(); return 1;
    case 0x3B4: case 0x3B5: case 0x3BA: *v = 0xFF; return 1;    /* no monochrome card */
    }
    return 0;
}

int video_port_out(uint16_t port, uint8_t v)
{
    switch (port) {
    case 0x3D4: crtc_i = v & 31; return 1;
    case 0x3D5: if (crtc_i < sizeof crtc) crtc[crtc_i] = v; return 1;
    case 0x3D8: mode_reg = v; g_cpu.mem[0x465] = v; return 1;
    case 0x3D9: color_sel = v; g_cpu.mem[0x466] = v; return 1;
    case 0x3B4: case 0x3B5: case 0x3B8: return 1;
    }
    return 0;
}

/* ---- scanout --------------------------------------------------------------- */

void video_compose(uint32_t *out, int *w, int *h)
{
    const uint8_t *v = g_cpu.mem + 0xB8000;
    unsigned start = ((unsigned)crtc[0x0C] << 8 | crtc[0x0D]) * 2;
    if (!(mode_reg & 0x02)) {                                  /* text */
        static uint32_t blink;
        int cols = (mode_reg & 1) ? 80 : 40;
        unsigned cur = (unsigned)crtc[0x0E] << 8 | crtc[0x0F];   /* the 6845's cursor */
        int cs = crtc[0x0A] & 0x1F, ce = crtc[0x0B] & 0x1F, hidden = (crtc[0x0A] & 0x60) == 0x20;
        blink++;
        *w = cols * 8; *h = 200;
        for (int r = 0; r < 25; r++)
            for (int c = 0; c < cols; c++) {
                unsigned at_ = (start + (r * cols + c) * 2) & 0x3FFF;
                uint8_t ch = v[at_], at = v[at_ + 1];
                uint32_t fg = cga_rgb[at & 15], bg = cga_rgb[(at >> 4) & ((mode_reg & 0x20) ? 7 : 15)];
                if ((mode_reg & 0x20) && (at & 0x80) && (blink & 32)) fg = bg;
                int is_cur = !hidden && (unsigned)(r * cols + c) == cur - start / 2 && (blink & 16);
                for (int y = 0; y < 8; y++) {
                    uint8_t bits = font8x8_cp437[ch][y];
                    if (is_cur && y >= cs && y <= ce) bits = 0xFF;
                    uint32_t *o = out + (r * 8 + y) * *w + c * 8;
                    for (int x = 0; x < 8; x++) o[x] = 0xFF000000u | ((bits & (0x80 >> x)) ? fg : bg);
                }
            }
        return;
    }
    *h = 200;
    if (mode_reg & 0x10) {                                     /* 640x200, one bit a pixel */
        uint32_t fg = 0xFF000000u | cga_rgb[color_sel & 15], bg = 0xFF000000u;
        *w = 640;
        for (int y = 0; y < 200; y++) {
            const uint8_t *row = v + (y & 1) * 0x2000 + (y >> 1) * 80;
            for (int x = 0; x < 640; x++) out[y * 640 + x] = (row[x >> 3] & (0x80 >> (x & 7))) ? fg : bg;
        }
        return;
    }
    /* 320x200, two bits a pixel: the background, then the palette 3D9h picks */
    uint32_t pal[4];
    int hi = (color_sel & 0x10) ? 8 : 0;
    pal[0] = cga_rgb[color_sel & 15];
    if (mode_reg & 0x04) { pal[1] = cga_rgb[3 + hi]; pal[2] = cga_rgb[4 + hi]; pal[3] = cga_rgb[7 + hi]; }
    else if (color_sel & 0x20) { pal[1] = cga_rgb[3 + hi]; pal[2] = cga_rgb[5 + hi]; pal[3] = cga_rgb[7 + hi]; }
    else { pal[1] = cga_rgb[2 + hi]; pal[2] = cga_rgb[4 + hi]; pal[3] = cga_rgb[6 + hi]; }
    *w = 320;
    for (int y = 0; y < 200; y++) {
        const uint8_t *row = v + (y & 1) * 0x2000 + (y >> 1) * 80;
        for (int x = 0; x < 320; x++)
            out[y * 320 + x] = 0xFF000000u | pal[(row[x >> 2] >> (6 - 2 * (x & 3))) & 3];
    }
}
