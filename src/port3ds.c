/*
 * port3ds.c - Rogue on a Nintendo 3DS: the host side of src/host.c (built
 * with devkitARM, tools/build3ds.sh). The lifted game and the PC under it are
 * the same code the Windows and Linux builds run.
 *
 * Top screen:    the whole 80x25 text screen, five pixels a column (80 x 5 =
 *                400), in a font made from the PC's 8x8 one; the title picture
 *                1:1.
 * Bottom screen: 40 columns x 18 rows around the rogue at the PC's own 8x8,
 *                and a bar of 24 command keys for the stylus.
 *
 * Pad: d-pad and circle pad move (hjkl, the circle pad's diagonals yubn), with
 * L held they run (HJKL...). A Space (--More--), B Esc, X the system keyboard,
 * Y search, R rest, START Enter, SELECT inventory, SELECT+START quit.
 *
 * Files: sdmc:/3ds/rogue/ holds ROGUE.PIC and ROGUE.SCR (the game's data),
 * saves/ (rogue.sav, rogue.opt, the top ten), log.txt, and optionally args.txt:
 * a command line for src/main.c, where KEY=VALUE words set the environment
 * ('~' is a space in a value). ROGUE_SCREENS=10,30 writes both screens, as
 * shown, to screens-10.bmp and screens-30.bmp at those seconds.
 */
#include "machine.h"
#include "recomp16/platform/font8x8.h"
#include <3ds.h>
#include <unistd.h>

u32 __stacksize__ = 2u << 20;             /* lifted call chains are deep */

int rogue_main(int argc, char **argv);

static uint8_t font5[256][8];             /* 4 pixels a row, MSB first, from font8x8 */
static uint32_t t0;

static const uint16_t cga565[16] = {
    0x0000, 0x0015, 0x0540, 0x0555, 0xA800, 0xA815, 0xAAA0, 0xAD55,
    0x52AA, 0x52BF, 0x57EA, 0x57FF, 0xFAAA, 0xFABF, 0xFFEA, 0xFFFF };

static uint16_t to565(uint32_t c) { return (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x1F)); }

/* ---- the key bar ---------------------------------------------------------- */

static const struct { const char *key, *label; } bar[24] = {
    {">", "down"}, {"<", "up"}, {"s", "search"}, {".", "rest"}, {"i", "pack"}, {"e", "eat"}, {"q", "quaff"}, {"r", "read"},
    {"w", "wield"}, {"W", "wear"}, {"T", "unwear"}, {"P", "ring+"}, {"R", "ring-"}, {"d", "drop"}, {"t", "throw"}, {"z", "zap"},
    {"f", "fight"}, {"S", "save"}, {"?", "help"}, {"/", "what"}, {"^", "trap"}, {"\033", "esc"}, {"\r", "enter"}, {"", "type"} };
#define BAR_Y 144                          /* 3 rows of 40x32 keys below the map view */

static void put(uint16_t *fb, int H, int x, int y, uint16_t c) { fb[x * H + (H - 1 - y)] = c; }

static void glyph8(uint16_t *fb, int H, int x, int y, uint8_t ch, uint16_t fg, uint16_t bg)
{
    for (int r = 0; r < 8; r++)
        for (int k = 0; k < 8; k++) put(fb, H, x + k, y + r, (font8x8_cp437[ch][r] & (0x80 >> k)) ? fg : bg);
}

static void glyph5(uint16_t *fb, int H, int x, int y, uint8_t ch, uint16_t fg, uint16_t bg)
{
    for (int r = 0; r < 8; r++)
        for (int k = 0; k < 5; k++) put(fb, H, x + k, y + r, (k < 4 && (font5[ch][r] & (8 >> k))) ? fg : bg);
}

static void draw_bar(uint16_t *bot, int pressed)
{
    for (int i = 0; i < 24; i++) {
        int x0 = (i % 8) * 40, y0 = BAR_Y + (i / 8) * 32;
        uint16_t bg = i == pressed ? 0x52AA : 0x2104, edge = 0x8410;
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 40; x++) put(bot, 240, x0 + x, y0 + y, (x == 0 || y == 0 || x == 39 || y == 31) ? edge : bg);
        const char *k = bar[i].key;
        const char *shown = !*k ? "ABC" : *k == '\033' ? "Esc" : *k == '\r' ? "Ent" : k;
        int n = (int)strlen(shown);
        for (int c = 0; c < n; c++) glyph8(bot, 240, x0 + 20 - n * 4 + c * 8, y0 + 5, (uint8_t)shown[c], 0xFFEA, bg);
        n = (int)strlen(bar[i].label);
        for (int c = 0; c < n; c++) glyph5(bot, 240, x0 + 20 - (n * 5) / 2 + c * 5, y0 + 19, (uint8_t)bar[i].label[c], 0xAD55, bg);
    }
}

/* ---- the screens -------------------------------------------------------------- */

static void screens_bmp(const char *path, const uint16_t *top, const uint16_t *bot)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    uint8_t hd[54] = { 'B', 'M' };
    *(uint32_t *)(hd + 2) = 54 + 400 * 480 * 3; *(uint32_t *)(hd + 10) = 54; *(uint32_t *)(hd + 14) = 40;
    *(int32_t *)(hd + 18) = 400; *(int32_t *)(hd + 22) = -480; *(uint16_t *)(hd + 26) = 1; *(uint16_t *)(hd + 28) = 24;
    fwrite(hd, 1, 54, f);
    static uint8_t line[400 * 3];
    for (int y = 0; y < 480; y++) {
        for (int x = 0; x < 400; x++) {
            uint16_t p = 0;
            if (y < 240) p = top[x * 240 + 239 - y];
            else if (x >= 40 && x < 360) p = bot[(x - 40) * 240 + 239 - (y - 240)];
            line[3 * x] = (uint8_t)((p & 31) << 3); line[3 * x + 1] = (uint8_t)((p >> 5 & 63) << 2); line[3 * x + 2] = (uint8_t)((p >> 11) << 3);
        }
        fwrite(line, 1, sizeof line, f);
    }
    fclose(f);
}

static int pressed_key = -1;

void port3ds_frame(const uint32_t *px, int w, int h)
{
    uint16_t *top = (uint16_t *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
    uint16_t *bot = (uint16_t *)gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    memset(top, 0, 400 * 240 * 2);
    memset(bot, 0, 320 * 240 * 2);
    const uint8_t *v = g_cpu.mem + 0xB8000 + (g_cpu.mem[0x44E] | g_cpu.mem[0x44F] << 8);
    int text = video_mode() <= 3, cols = video_cols();
    if (text && cols == 80) {
        /* top: every cell, 5x8 */
        for (int r = 0; r < 25; r++)
            for (int c = 0; c < 80; c++) {
                uint8_t ch = v[(r * 80 + c) * 2], at = v[(r * 80 + c) * 2 + 1];
                glyph5(top, 240, c * 5, 20 + r * 8, ch, cga565[at & 15], cga565[(at >> 4) & 7]);
            }
        /* bottom: 40 x 18 cells around the rogue (the smiley, character 1), 8x8 */
        int pr = 12, pc = 40;
        for (int i = 80; i < 80 * 24; i++) if (v[i * 2] == 1) { pr = i / 80; pc = i % 80; break; }
        int c0 = pc - 20, r0 = pr - 9;
        if (c0 < 0) c0 = 0; if (c0 > 40) c0 = 40;
        if (r0 < 0) r0 = 0; if (r0 > 25 - 18) r0 = 25 - 18;
        for (int r = 0; r < 18; r++)
            for (int c = 0; c < 40; c++) {
                const uint8_t *cell = &v[((r0 + r) * 80 + c0 + c) * 2];
                glyph8(bot, 240, c * 8, r * 8, cell[0], cga565[cell[1] & 15], cga565[(cell[1] >> 4) & 7]);
            }
    } else {
        /* graphics (the title) or 40 columns: the PC's frame, 1:1 in the middle of the top screen */
        int ox = (400 - w) / 2, oy = (240 - h) / 2;
        for (int y = 0; y < h && y < 240; y++)
            for (int x = 0; x < w && x < 400; x++) put(top, 240, ox + x, oy + y, to565(px[y * w + x]));
    }
    draw_bar(bot, pressed_key);

    {   /* ROGUE_SCREENS=10,30: both screens as shown at those seconds */
        static const char *p;
        static int init;
        if (!init) { init = 1; p = getenv("ROGUE_SCREENS"); }
        double s = (svcGetSystemTick() / (double)SYSCLOCK_ARM11) - t0 / 1000.0;
        while (p && *p && s >= atof(p)) {
            char path[64]; snprintf(path, sizeof path, "screens-%d.bmp", atoi(p));
            screens_bmp(path, top, bot);
            fprintf(stderr, "[3ds] %s at %.1f s\n", path, s);
            p = strchr(p, ',');
            if (p) p++;
        }
    }
    gfxFlushBuffers();
    gfxSwapBuffers();

    /* ---- input, once a frame ---- */
    if (!aptMainLoop()) dos_exit(0);
    hidScanInput();
    u32 held = hidKeysHeld(), down = hidKeysDown();
    if ((held & KEY_SELECT) && (held & KEY_START)) dos_exit(0);
    int run = (held & KEY_L) != 0;
    /* directions: on the press, then repeating after 300 ms while held */
    static u64 since;
    static int last_dir;
    circlePosition cp; hidCircleRead(&cp);
    int dx = (held & KEY_DLEFT) ? -1 : (held & KEY_DRIGHT) ? 1 : cp.dx < -60 ? -1 : cp.dx > 60 ? 1 : 0;
    int dy = (held & KEY_DUP) ? -1 : (held & KEY_DDOWN) ? 1 : cp.dy > 60 ? -1 : cp.dy < -60 ? 1 : 0;
    int dir = (dy + 1) * 3 + (dx + 1);
    static const char dirs[] = "ykuh.lbjn";
    u64 now = svcGetSystemTick();
    if (dir != 4) {
        if (dir != last_dir || now - since > (u64)SYSCLOCK_ARM11 * 3 / 10) {
            char s[2] = { dirs[dir], 0 };
            if (run) s[0] = (char)(s[0] - 32);
            kbd_type(s);
            since = dir != last_dir ? now : now - (u64)SYSCLOCK_ARM11 * 18 / 100;   /* then every 120 ms */
        }
    }
    last_dir = dir;
    if (down & KEY_A) kbd_type(" ");
    if (down & KEY_B) kbd_type("\033");
    if (down & KEY_Y) kbd_type("s");
    if (down & KEY_R) kbd_type(".");
    if ((down & KEY_START) && !(held & KEY_SELECT)) kbd_type("\r");
    if ((down & KEY_SELECT) && !(held & KEY_START)) kbd_type("i");
    pressed_key = -1;
    if (held & KEY_TOUCH) {
        touchPosition t; hidTouchRead(&t);
        if (t.py >= BAR_Y) pressed_key = (t.py - BAR_Y) / 32 * 8 + t.px / 40;
    }
    if ((down & KEY_TOUCH) && pressed_key >= 0 && pressed_key < 24) {
        if (*bar[pressed_key].key) kbd_type(bar[pressed_key].key);
        else down |= KEY_X;
    }
    if (down & KEY_X) {                    /* the system keyboard: what is typed goes in as keys */
        static SwkbdState kb; char s[64] = "";
        swkbdInit(&kb, SWKBD_TYPE_QWERTY, 2, sizeof s - 1);
        swkbdSetFeatures(&kb, SWKBD_PREDICTIVE_INPUT);
        if (swkbdInputText(&kb, s, sizeof s) == SWKBD_BUTTON_CONFIRM) kbd_type(s);
    }
}

void port3ds_audio(const int16_t *s, int frames) { (void)s; (void)frames; }   /* ponytail: no ndsp yet; the speaker's beeps are silent here */

void port3ds_init(void) {}

void port3ds_shutdown(void) {}

uint64_t port3ds_us(void) { return (uint64_t)(svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000000.0)); }

int main(int argc, char **argv)
{
    gfxInit(GSP_RGB565_OES, GSP_RGB565_OES, false);
    osSetSpeedupEnable(true);
    chdir("sdmc:/3ds/rogue/");
    freopen("log.txt", "w", stderr);
    setvbuf(stderr, NULL, _IONBF, 0);
    t0 = (uint32_t)(svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000));
    for (int ch = 0; ch < 256; ch++)       /* columns {0,1} {2} {3,4} {5,6} of the 8x8 glyph */
        for (int r = 0; r < 8; r++) {
            uint8_t b = font8x8_cp437[ch][r];
            font5[ch][r] = (uint8_t)(((b & 0xC0) ? 8 : 0) | ((b & 0x20) ? 4 : 0) | ((b & 0x18) ? 2 : 0) | ((b & 0x06) ? 1 : 0));
        }
    static char argbuf[4096], *av[64];
    int ac = 1;
    av[0] = "rogue";
    av[ac++] = "--data"; av[ac++] = ".";
    av[ac++] = "--save"; av[ac++] = "saves";
    FILE *af = fopen("args.txt", "r");
    if (af) {
        argbuf[fread(argbuf, 1, sizeof argbuf - 1, af)] = 0;
        fclose(af);
        for (char *t = strtok(argbuf, " \t\r\n"); t && ac < 63; t = strtok(NULL, " \t\r\n")) {
            char *eq = strchr(t, '=');
            if (eq && t[0] != '-') {
                *eq = 0;
                for (char *q = eq + 1; *q; q++) if (*q == '~') *q = ' ';
                setenv(t, eq + 1, 1);
            } else av[ac++] = t;
        }
    }
    (void)argc; (void)argv;               /* Azahar starts a .3dsx with argc 0 */
    int rc = rogue_main(ac, av);
    fprintf(stderr, "[3ds] exit %d\n", rc);
    gfxExit();
    return rc;
}
