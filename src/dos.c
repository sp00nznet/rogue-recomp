/*
 * dos.c - DOS and the BIOS, as much of them as Rogue and the Aztec C runtime
 * under it call: files, memory, the console, the keyboard (INT 9 and 16h),
 * video (INT 10h, over src/video.c) and the clock.
 *
 * Files: the game's directory is only ever read. Anything the game creates or
 * writes -- rogue.sav, rogue.opt, the top-ten file -- goes to a separate save
 * directory, and reads look there first, so the Steam install is never
 * modified (a file opened read/write is copied over on first open).
 *
 * From the SQ1 / Stunts recomps' dos.c, without EMS, the mouse, MSCDEX and the
 * sound drivers, and with a real BIOS keyboard (shift states, the keypad,
 * function keys), which Rogue's commands need.
 */
#include "machine.h"
#include <setjmp.h>
#include <stdarg.h>
#include <time.h>
#include <ctype.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <io.h>
#else
#include <dirent.h>
#include <unistd.h>
#endif

#define STUB_SEG 0xF000          /* the "BIOS" every unhooked vector points into */
#define ENV_SEG  0x00E0
#define MEM_TOP  0xA000

jmp_buf g_exit_jmp;
int g_exit_code;

uint16_t bios_stub_seg(void) { return STUB_SEG; }

/* ---- the DOS memory arena ------------------------------------------------ */

typedef struct { uint16_t seg, paras; } Block;   /* seg = first usable paragraph */
static Block arena[64];
static int narena;

static void arena_sort(void)
{
    for (int i = 1; i < narena; i++)
        for (int j = i; j > 0 && arena[j].seg < arena[j - 1].seg; j--) {
            Block t = arena[j]; arena[j] = arena[j - 1]; arena[j - 1] = t;
        }
}

static unsigned room_after(int i)
{
    unsigned end = (i + 1 < narena) ? arena[i + 1].seg - 1u : MEM_TOP;
    return end - arena[i].seg;
}

static int arena_find(uint16_t seg)
{
    for (int i = 0; i < narena; i++) if (arena[i].seg == seg) return i;
    return -1;
}

static unsigned largest_free(void)
{
    unsigned best = 0, lo = g_psp_seg - 1u;
    for (int i = 0; i <= narena; i++) {
        unsigned hi = (i < narena) ? arena[i].seg - 1u : MEM_TOP;
        if (hi > lo + 1 && hi - lo - 1 > best) best = hi - lo - 1;
        if (i < narena) lo = arena[i].seg + arena[i].paras;
    }
    return best;
}

static int arena_alloc(uint16_t paras, uint16_t *seg)
{
    unsigned lo = g_psp_seg - 1u;
    for (int i = 0; i <= narena; i++) {
        unsigned hi = (i < narena) ? arena[i].seg - 1u : MEM_TOP;
        if (hi > lo + 1 && hi - lo - 1 >= paras) {
            arena[narena].seg = (uint16_t)(lo + 1);
            arena[narena].paras = paras;
            *seg = (uint16_t)(lo + 1);
            narena++; arena_sort();
            return 1;
        }
        if (i < narena) lo = arena[i].seg + arena[i].paras;
    }
    return 0;
}

/* ---- file handles ---------------------------------------------------------- */

#define MAXH 40
static FILE *fh[MAXH];

static void read_asciiz(uint16_t seg, uint16_t off, char *out, int n)
{
    int i = 0;
    for (; i < n - 1; i++) {
        char c = (char)g_cpu.mem[seg_off(seg, (uint16_t)(off + i))];
        if (!c) break;
        out[i] = c;
    }
    out[i] = 0;
}

/* DOS paths carry a drive and backslashes; the game's files are all flat. */
static const char *base_name(const char *p)
{
    const char *b = p;
    if (b[0] && b[1] == ':') b += 2;
    for (const char *s = b; *s; s++) if (*s == '\\' || *s == '/') b = s + 1;
    return b;
}

static void join(char *out, size_t n, const char *dir, const char *name)
{
    snprintf(out, n, "%s/%s", dir, name);
#if !defined(_WIN32) && !defined(__3DS__)
    /* DOS names are any case; a Linux copy of the game may be lower case */
    struct stat st;
    if (stat(out, &st) == 0) return;
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d)) != NULL; )
        if (!strcasecmp(e->d_name, name)) { snprintf(out, n, "%s/%s", dir, e->d_name); break; }
    if (d) closedir(d);
#endif
}

static int exists(const char *p) { struct stat st; return stat(p, &st) == 0 && !(st.st_mode & S_IFDIR); }

static void copy_file(const char *from, const char *to)
{
    FILE *a = fopen(from, "rb"), *b = a ? fopen(to, "wb") : NULL;
    char buf[16384]; size_t n;
    while (a && b && (n = fread(buf, 1, sizeof buf, a)) > 0) fwrite(buf, 1, n, b);
    if (a) fclose(a);
    if (b) fclose(b);
}

static FILE *open_game(const char *dosname, int mode /*0 r,1 w,2 rw*/, int create)
{
    char sp[512], dp[512];
    const char *b = base_name(dosname);
    if (!*b) return NULL;
    join(sp, sizeof sp, g_opt.savedir, b);
    join(dp, sizeof dp, g_opt.datadir, b);
    if (create) return fopen(sp, "w+b");
    if (mode == 0) {
        FILE *f = fopen(sp, "rb");
        return f ? f : fopen(dp, "rb");
    }
    if (!exists(sp) && exists(dp)) copy_file(dp, sp);
    return fopen(sp, "r+b");
}

static int new_handle(FILE *f)
{
    for (int i = 5; i < MAXH; i++) if (!fh[i]) { fh[i] = f; return i; }
    fclose(f);
    return -1;
}

/* ---- text console (DOS writes, INT 10h teletype) ----------------------------- */

/* The 6845's cursor where the BIOS keeps the active page's (0040:0050 + 2 * page). */
static void bios_cursor_sync(void)
{
    uint8_t *m = g_cpu.mem;
    int p = m[0x462] & 7;
    unsigned pos = (m[0x44E] | m[0x44F] << 8) / 2 + m[0x451 + 2 * p] * video_cols() + m[0x450 + 2 * p];
    video_port_out(0x3D4, 0x0E); video_port_out(0x3D5, (uint8_t)(pos >> 8));
    video_port_out(0x3D4, 0x0F); video_port_out(0x3D5, (uint8_t)pos);
}

static void tty_putc(uint8_t c)
{
    int cols = video_cols(), p = g_cpu.mem[0x462] & 7;
    uint8_t *t = g_cpu.mem + 0xB8000 + (g_cpu.mem[0x44E] | g_cpu.mem[0x44F] << 8);
    uint8_t *cx = &g_cpu.mem[0x450 + 2 * p], *cy = &g_cpu.mem[0x451 + 2 * p];
    if (video_mode() > 3 && video_mode() != 7) return;
    if (c == '\r') *cx = 0;
    else if (c == '\n') (*cy)++;
    else if (c == 8) { if (*cx) (*cx)--; }
    else if (c == 7) {}
    else {
        t[(*cy * cols + *cx) * 2] = c;
        if (++*cx >= cols) { *cx = 0; (*cy)++; }
    }
    if (*cy >= 25) {
        memmove(t, t + cols * 2, cols * 2 * 24);
        for (int i = 0; i < cols; i++) { t[24 * cols * 2 + i * 2] = ' '; t[24 * cols * 2 + i * 2 + 1] = 7; }
        *cy = 24;
    }
    bios_cursor_sync();
}

static void con_write(const uint8_t *p, int n)
{
    if (g_opt.trace) { fwrite(p, 1, n, stderr); }
    for (int i = 0; i < n; i++) tty_putc(p[i]);
}

/* ---- BIOS keyboard ------------------------------------------------------------- */

static uint16_t keybuf[16];
static int kb_head, kb_tail;

void bios_key_push(uint8_t scan, uint8_t ascii)
{
    int n = (kb_tail + 1) & 15;
    if (n != kb_head) { keybuf[kb_tail] = (uint16_t)(scan << 8 | ascii); kb_tail = n; }
}

int bios_key_count(void) { return (kb_tail - kb_head) & 15; }

static int key_wait(int peek, uint16_t *out)
{
    for (;;) {
        if (kb_head != kb_tail) {
            *out = keybuf[kb_head];
            if (!peek) kb_head = (kb_head + 1) & 15;
            return 1;
        }
        if (peek) return 0;
        recomp_tick(&g_cpu);
        if (!g_opt.headless || g_opt.realtime) {
#ifdef _WIN32
            Sleep(1);
#else
            usleep(1000);
#endif
        }
    }
}

/* Scancode set 1 to (scan, ASCII), as the PC BIOS's INT 9 does it. */
static const char k_lo[0x3A] = "\0\0331234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
static const char k_hi[0x3A] = "\0\033!@#$%^&*()_+\b\0QWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
static const char k_pad[] = "789-456+1230.";               /* 47h-53h with Num Lock */

static void int9(void)
{
    static int e0;
    uint8_t sc, *sh = &g_cpu.mem[0x417];
    machine_port_in(0x60, &sc);
    if (sc == 0xE0) { e0 = 1; return; }
    int ext = e0; e0 = 0;
    int up = sc & 0x80, k = sc & 0x7F;
    switch (k) {                                            /* the shift keys */
    case 0x2A: if (ext) return; if (up) *sh &= ~2; else *sh |= 2; return;
    case 0x36: if (up) *sh &= ~1; else *sh |= 1; return;
    case 0x1D: if (up) *sh &= ~4; else *sh |= 4; return;
    case 0x38: if (up) *sh &= ~8; else *sh |= 8; return;
    case 0x3A: if (!up) *sh ^= 0x40; return;                /* Caps Lock */
    case 0x45: if (!up) *sh ^= 0x20; return;                /* Num Lock */
    case 0x46: if (!up) *sh ^= 0x10; return;                /* Scroll Lock */
    }
    if (up) return;
    int shift = (*sh & 3) != 0, ctrl = (*sh & 4) != 0, alt = (*sh & 8) != 0;
    if (k == 0x52 && !ext && !shift && !(*sh & 0x20)) *sh ^= 0x80;   /* Insert toggles */
    if (k >= 0x3B && k <= 0x44) {                           /* F1-F10 */
        bios_key_push((uint8_t)(k + (alt ? 0x2D : ctrl ? 0x23 : shift ? 0x19 : 0)), 0);
        return;
    }
    if (k >= 0x47 && k <= 0x53) {                           /* the keypad, or the grey keys */
        int digits = !ext && (((*sh & 0x20) != 0) ^ shift);
        if (digits) bios_key_push((uint8_t)k, (uint8_t)k_pad[k - 0x47]);
        else if (k == 0x4A || k == 0x4E) bios_key_push((uint8_t)k, (uint8_t)k_pad[k - 0x47]);
        else bios_key_push((uint8_t)k, 0);
        return;
    }
    if (k >= 0x3A) return;
    char c = shift ? k_hi[k] : k_lo[k];
    if (isalpha((unsigned char)c) && (*sh & 0x40)) c = (char)(shift ? tolower(c) : toupper(c));
    if (alt) { bios_key_push((uint8_t)k, 0); return; }
    if (ctrl) {
        if (isalpha((unsigned char)c)) c = (char)(toupper(c) - '@');
        else if (k == 0x1C) c = 10;
        else if (k == 0x0E) c = 0x7F;
        else if (k == 0x1A || k == 0x1B || k == 0x2B) c = (char)(k_lo[k] - 0x40);   /* ^[ ^] ^\ */
        else return;
    }
    if (k == 0x0F && shift) { bios_key_push(0x0F, 0); return; }   /* back tab */
    bios_key_push((uint8_t)k, (uint8_t)c);
}

/* The date and time DOS reports. Deterministic runs see 1 January 1985, noon
 * plus emulated time, so nothing the game derives from the clock varies. */
static void dos_clock(struct tm *out)
{
    if (g_opt.headless && !g_opt.realtime) {
        struct tm t = { 0 };
        t.tm_year = 85; t.tm_mon = 0; t.tm_mday = 1; t.tm_hour = 12;
        t.tm_sec = (int)(emu_us() / 1000000);
        t.tm_isdst = -1;
        mktime(&t);
        *out = t;
        return;
    }
    time_t now = time(NULL);
    *out = *localtime(&now);
}

/* ---- boot ------------------------------------------------------------------- */

extern const unsigned g_image_len, g_nrelocs;
extern const uint16_t g_relocs[][2];
extern const uint8_t g_image[];

void dos_boot(CPU *cpu)
{
    uint8_t *m = cpu->mem;
    for (int i = 0; i < 256; i++) {          /* IVT: every vector into the stub segment */
        m[i * 4] = (uint8_t)i; m[i * 4 + 1] = 0;
        m[i * 4 + 2] = STUB_SEG & 0xFF; m[i * 4 + 3] = STUB_SEG >> 8;
    }
    /* BIOS data area: an IBM PC with a colour/graphics adapter, 640 KB, 2 floppies */
    m[0x410] = 0x6D; m[0x411] = 0x00;        /* 2 floppies, 80x25 colour, 8087 absent */
    m[0x413] = 640 & 0xFF; m[0x414] = 640 >> 8;
    m[0x463] = 0xD4; m[0x464] = 0x03;        /* CRTC at 3D4h */
    m[0xFFFFE] = 0xFF;                       /* model byte: PC */
    video_set_mode(3);

    {   /* environment and argv[0] */
        char env[256]; int n = 0;
        const char *vars[] = { "COMSPEC=C:\\COMMAND.COM", "PATH=C:\\", NULL };
        for (int i = 0; vars[i]; i++) { strcpy(env + n, vars[i]); n += (int)strlen(vars[i]) + 1; }
        env[n++] = 0; env[n++] = 1; env[n++] = 0;
        n += sprintf(env + n, "C:\\ROGUE\\ROGUE.EXE") + 1;
        memcpy(m + ENV_SEG * 16, env, n);
    }
    arena[narena++] = (Block){ ENV_SEG, 0x1F };

    uint8_t *psp = m + g_psp_seg * 16;
    psp[0] = 0xCD; psp[1] = 0x20;
    psp[2] = MEM_TOP & 0xFF; psp[3] = MEM_TOP >> 8;
    psp[0x2C] = ENV_SEG & 0xFF; psp[0x2D] = ENV_SEG >> 8;
    {
        const char *a = g_opt.args ? g_opt.args : "";
        int n = (int)strlen(a);
        if (n > 125) n = 125;
        psp[0x80] = (uint8_t)(n ? n + 1 : 0);
        if (n) { psp[0x81] = ' '; memcpy(psp + 0x82, a, n); }
        psp[0x81 + (n ? n + 1 : 0)] = 0x0D;
    }
    arena[narena++] = (Block){ g_psp_seg, (uint16_t)(MEM_TOP - g_psp_seg) };
    arena_sort();

    memcpy(m + g_load_seg * 16, g_image, g_image_len);   /* image + relocations, as DOS loads it */
    for (unsigned i = 0; i < g_nrelocs; i++) {
        uint32_t a = (uint32_t)(g_load_seg + g_relocs[i][1]) * 16 + g_relocs[i][0];
        uint16_t w = (uint16_t)((m[a] | m[a + 1] << 8) + g_load_seg);
        m[a] = (uint8_t)w; m[a + 1] = (uint8_t)(w >> 8);
    }
    cpu->cs = (uint16_t)(g_load_seg + g_entry_cs); cpu->ip = g_entry_ip;
    cpu->ss = (uint16_t)(g_load_seg + g_entry_ss); cpu->sp = g_entry_sp;
    cpu->ds = cpu->es = g_psp_seg;
    cpu->flags = 0x0202;
}

void dos_exit(int code)
{
    g_exit_code = code;
    trace("[dos] exit %d\n", code);
    longjmp(g_exit_jmp, 1);
}

/* ---- INT 21h ------------------------------------------------------------- */

static uint8_t cur_drive = 2;
static uint16_t dta_seg = 0, dta_off = 0x80;
#define CF_SET(c)   ((c)->flags |= FLAG_CF)
#define CF_CLR(c)   ((c)->flags &= ~FLAG_CF)
static void fail(CPU *c, uint16_t err) { c->ax = err; CF_SET(c); }

void dos_int21(CPU *c)
{
    char name[260];
    uint8_t ah = c->ah;
    trace("[dos] AH=%02X AL=%02X BX=%04X CX=%04X DX=%04X DS=%04X\n", ah, c->al, c->bx, c->cx, c->dx, c->ds);
    switch (ah) {
    case 0x02: { uint8_t ch = c->dl; con_write(&ch, 1); c->al = ch; break; }
    case 0x06:
        if (c->dl == 0xFF) {
            uint16_t k;
            if (key_wait(1, &k)) { key_wait(0, &k); c->al = (uint8_t)k; c->flags &= ~FLAG_ZF; }
            else { c->al = 0; c->flags |= FLAG_ZF; recomp_tick(c); }
        } else { uint8_t ch = c->dl; con_write(&ch, 1); }
        break;
    case 0x01: case 0x07: case 0x08: { uint16_t k; key_wait(0, &k); c->al = (uint8_t)k; break; }
    case 0x09: {
        uint16_t o = c->dx; uint8_t ch;
        while ((ch = g_cpu.mem[seg_off(c->ds, o++)]) != '$') con_write(&ch, 1);
        c->al = '$'; break;
    }
    case 0x0B: { uint16_t k; c->al = key_wait(1, &k) ? 0xFF : 0; recomp_tick(c); break; }
    case 0x0C: kb_head = kb_tail; if (c->al == 1 || c->al == 6 || c->al == 7 || c->al == 8) { c->ah = c->al; dos_int21(c); } break;
    case 0x0D: break;
    case 0x0E: if (c->dl < 26) cur_drive = c->dl; c->al = 3; break;
    case 0x19: c->al = cur_drive; break;
    case 0x1A: dta_seg = c->ds; dta_off = c->dx; break;
    case 0x25: {
        uint32_t a = c->al * 4u;
        g_cpu.mem[a] = (uint8_t)c->dx; g_cpu.mem[a + 1] = (uint8_t)(c->dx >> 8);
        g_cpu.mem[a + 2] = (uint8_t)c->ds; g_cpu.mem[a + 3] = (uint8_t)(c->ds >> 8);
        trace("[dos] set vector %02X -> %04X:%04X\n", c->al, c->ds, c->dx);
        break;
    }
    case 0x2A: { struct tm tm; dos_clock(&tm);
        c->cx = (uint16_t)(tm.tm_year + 1900); c->dh = (uint8_t)(tm.tm_mon + 1);
        c->dl = (uint8_t)tm.tm_mday; c->al = (uint8_t)tm.tm_wday; break; }
    case 0x2C: { struct tm tm; dos_clock(&tm);
        c->ch = (uint8_t)tm.tm_hour; c->cl = (uint8_t)tm.tm_min; c->dh = (uint8_t)tm.tm_sec;
        c->dl = (uint8_t)((emu_us() / 10000) % 100); break; }
    case 0x2F: c->es = dta_seg; c->bx = dta_off; break;
    case 0x30: c->ax = 0x1E03; c->bx = 0; c->cx = 0; break;   /* DOS 3.30 */
    case 0x33: if (c->al == 0) c->dl = 0; break;
    case 0x35: {
        uint32_t a = c->al * 4u;
        c->bx = (uint16_t)(g_cpu.mem[a] | g_cpu.mem[a + 1] << 8);
        c->es = (uint16_t)(g_cpu.mem[a + 2] | g_cpu.mem[a + 3] << 8);
        break;
    }
    case 0x36: c->ax = 4; c->bx = 0x7FFF; c->cx = 512; c->dx = 0xFFFF; break;   /* free space: plenty */
    case 0x39: case 0x3A: case 0x3B: CF_CLR(c); break;    /* there is one directory */
    case 0x3C: {
        read_asciiz(c->ds, c->dx, name, sizeof name);
        FILE *f = open_game(name, 1, 1);
        int h = f ? new_handle(f) : -1;
        trace("[dos] create %s -> %d\n", name, h);
        if (h < 0) { fail(c, 3); break; }
        c->ax = (uint16_t)h; CF_CLR(c); break;
    }
    case 0x3D: {
        read_asciiz(c->ds, c->dx, name, sizeof name);
        FILE *f = open_game(name, c->al & 3, 0);
        int h = f ? new_handle(f) : -1;
        trace("[dos] open %s mode %d -> %d\n", name, c->al & 3, h);
        if (h < 0) { fail(c, 2); break; }
        c->ax = (uint16_t)h; CF_CLR(c); break;
    }
    case 0x3E:
        if (c->bx < MAXH && fh[c->bx]) { fclose(fh[c->bx]); fh[c->bx] = NULL; }
        CF_CLR(c); break;
    case 0x3F: {
        uint16_t h = c->bx, n = c->cx;
        if (h == 0) { uint16_t k; key_wait(0, &k); g_cpu.mem[seg_off(c->ds, c->dx)] = (uint8_t)k; c->ax = 1; CF_CLR(c); break; }
        if (h >= MAXH || !fh[h]) { fail(c, 6); break; }
        size_t got = fread(&g_cpu.mem[seg_off(c->ds, c->dx)], 1, n, fh[h]);
        c->ax = (uint16_t)got; CF_CLR(c); break;
    }
    case 0x40: {
        uint16_t h = c->bx, n = c->cx;
        if (h == 1 || h == 2) { con_write(&g_cpu.mem[seg_off(c->ds, c->dx)], n); c->ax = n; CF_CLR(c); break; }
        if (h >= MAXH || !fh[h]) { fail(c, 6); break; }
        if (n == 0) {                                /* truncate at the current position */
            fflush(fh[h]);
#ifdef _WIN32
            _chsize(_fileno(fh[h]), ftell(fh[h]));
#else
            if (ftruncate(fileno(fh[h]), ftell(fh[h]))) {}
#endif
            c->ax = 0; CF_CLR(c); break;
        }
        c->ax = (uint16_t)fwrite(&g_cpu.mem[seg_off(c->ds, c->dx)], 1, n, fh[h]);
        CF_CLR(c); break;
    }
    case 0x41: {
        read_asciiz(c->ds, c->dx, name, sizeof name);
        char sp[512]; join(sp, sizeof sp, g_opt.savedir, base_name(name));
        trace("[dos] delete %s\n", name);
        if (remove(sp) != 0) { fail(c, 2); break; }
        CF_CLR(c); break;
    }
    case 0x42: {
        uint16_t h = c->bx;
        if (h >= MAXH || !fh[h]) { fail(c, 6); break; }
        long off = (long)(int32_t)((uint32_t)c->cx << 16 | c->dx);
        fseek(fh[h], off, c->al == 0 ? SEEK_SET : c->al == 1 ? SEEK_CUR : SEEK_END);
        long p = ftell(fh[h]);
        c->ax = (uint16_t)p; c->dx = (uint16_t)(p >> 16); CF_CLR(c); break;
    }
    case 0x43: {
        read_asciiz(c->ds, c->dx, name, sizeof name);
        FILE *f = open_game(name, 0, 0);
        if (!f) { fail(c, 2); break; }
        fclose(f); c->cx = 0x20; CF_CLR(c); break;
    }
    case 0x44:
        switch (c->al) {
        case 0x00: c->dx = (c->bx < 3) ? 0x80D3 : 0x0002; break;
        case 0x01: break;
        case 0x06: case 0x07: c->al = 0xFF; break;
        case 0x08: c->ax = 1; break;
        default: c->ax = 1; CF_SET(c); return;
        }
        CF_CLR(c); break;
    case 0x47: g_cpu.mem[seg_off(c->ds, c->si)] = 0; CF_CLR(c); break;
    case 0x48: {
        uint16_t seg;
        if (arena_alloc(c->bx, &seg)) { c->ax = seg; CF_CLR(c); }
        else { c->bx = (uint16_t)largest_free(); fail(c, 8); }
        break;
    }
    case 0x49: {
        int i = arena_find(c->es);
        if (i < 0) { fail(c, 9); break; }
        arena[i] = arena[--narena]; arena_sort(); CF_CLR(c); break;
    }
    case 0x4A: {
        int i = arena_find(c->es);
        if (i < 0) { fail(c, 9); break; }
        unsigned max = room_after(i);
        if (c->bx > max) { arena[i].paras = (uint16_t)max; c->bx = (uint16_t)max; fail(c, 8); break; }
        arena[i].paras = c->bx; CF_CLR(c); break;
    }
    case 0x4C: dos_exit(c->al); break;
    case 0x51: case 0x62: c->bx = g_psp_seg; break;
    case 0x56: {
        char to[260], a[512], b[512];
        read_asciiz(c->ds, c->dx, name, sizeof name);
        read_asciiz(c->es, c->di, to, sizeof to);
        join(a, sizeof a, g_opt.savedir, base_name(name));
        join(b, sizeof b, g_opt.savedir, base_name(to));
        if (rename(a, b) != 0) { fail(c, 2); break; }
        CF_CLR(c); break;
    }
    case 0x57: if (c->al == 0) { c->cx = 0x6000; c->dx = 0x0A21; } CF_CLR(c); break;
    default:
        fprintf(stderr, "[dos] unhandled INT 21h AH=%02X AL=%02X\n", ah, c->al);
        fail(c, 1);
    }
}

/* ---- INT 10h ------------------------------------------------------------- */

void bios_int10(CPU *c)
{
    uint8_t *m = g_cpu.mem;
    int cols = video_cols(), act = m[0x462] & 7;
    unsigned psize = m[0x44C] | m[0x44D] << 8;
    /* text page p's cells, and the 6845's cursor kept on the active page's */
    #define PAGE(p) (m + 0xB8000 + ((p) & 7) * psize)
    #define CUR_COL(p) m[0x450 + 2 * ((p) & 7)]
    #define CUR_ROW(p) m[0x451 + 2 * ((p) & 7)]
    trace("[bios] INT 10h AX=%04X BX=%04X CX=%04X DX=%04X\n", c->ax, c->bx, c->cx, c->dx);
    switch (c->ah) {
    case 0x00: video_set_mode(c->al); bios_cursor_sync(); break;
    case 0x01:                                      /* cursor shape, into the 6845 too */
        m[0x460] = c->cl; m[0x461] = c->ch;
        video_port_out(0x3D4, 0x0A); video_port_out(0x3D5, c->ch);
        video_port_out(0x3D4, 0x0B); video_port_out(0x3D5, c->cl);
        break;
    case 0x02: CUR_COL(c->bh) = c->dl; CUR_ROW(c->bh) = c->dh; bios_cursor_sync(); break;
    case 0x03: c->dl = CUR_COL(c->bh); c->dh = CUR_ROW(c->bh); c->cl = m[0x460]; c->ch = m[0x461]; break;
    case 0x05: {                                    /* the active page: the 6845's start address */
        m[0x462] = c->al & 7;
        unsigned start = (c->al & 7) * psize;
        m[0x44E] = (uint8_t)start; m[0x44F] = (uint8_t)(start >> 8);
        video_port_out(0x3D4, 0x0C); video_port_out(0x3D5, (uint8_t)(start >> 9));
        video_port_out(0x3D4, 0x0D); video_port_out(0x3D5, (uint8_t)(start >> 1));
        bios_cursor_sync();
        break;
    }
    case 0x06: case 0x07: {                         /* scroll a window of the active page up / down */
        uint8_t *t = PAGE(act);
        int top = c->ch, left = c->cl, bot = c->dh, right = c->dl, n = c->al;
        if (bot > 24) bot = 24;
        if (right >= cols) right = cols - 1;
        int h = bot - top + 1;
        if (h <= 0) break;
        if (n <= 0 || n >= h) n = h;                /* AL 0: clear the window */
        for (int k = 0; k < h; k++) {
            int r = c->ah == 6 ? top + k : bot - k, from = c->ah == 6 ? r + n : r - n;
            for (int x = left; x <= right; x++) {
                uint8_t *d = &t[(r * cols + x) * 2];
                if (k < h - n) { const uint8_t *s = &t[(from * cols + x) * 2]; d[0] = s[0]; d[1] = s[1]; }
                else { d[0] = ' '; d[1] = c->bh; }
            }
        }
        break;
    }
    case 0x08: {
        uint8_t *p = PAGE(c->bh) + (CUR_ROW(c->bh) * cols + CUR_COL(c->bh)) * 2;
        c->al = p[0]; c->ah = p[1]; break;
    }
    case 0x09: case 0x0A: {
        uint8_t *t = PAGE(c->bh), *p = t + (CUR_ROW(c->bh) * cols + CUR_COL(c->bh)) * 2;
        for (int i = 0; i < c->cx && p < t + cols * 50; i++, p += 2) {
            p[0] = c->al; if (c->ah == 0x09) p[1] = c->bl;
        }
        break;
    }
    case 0x0B: {                                    /* CGA palette: the colour select register */
        uint8_t cs = m[0x466];
        if (c->bh == 0) cs = (uint8_t)((cs & 0xE0) | (c->bl & 0x1F));
        else cs = (uint8_t)((cs & ~0x20) | ((c->bl & 1) << 5));
        video_port_out(0x3D9, cs);
        break;
    }
    case 0x0E: tty_putc(c->al); break;
    case 0x0F: c->al = (uint8_t)video_mode(); c->ah = (uint8_t)cols; c->bh = (uint8_t)act; break;
    case 0x10: case 0x11: case 0x12: case 0x1A: break;   /* EGA/VGA services: a CGA has none */
    default: trace("[bios] INT 10h AH=%02X\n", c->ah);
    }
    #undef PAGE
    #undef CUR_COL
    #undef CUR_ROW
}

/* ---- INT 16h ------------------------------------------------------------- */

static void bios_int16_builtin(CPU *c)
{
    uint16_t k;
    switch (c->ah) {
    case 0x00: case 0x10: key_wait(0, &k); c->ax = k; break;
    case 0x01: case 0x11:
        if (key_wait(1, &k)) { c->ax = k; c->flags &= ~FLAG_ZF; }
        else c->flags |= FLAG_ZF;
        recomp_tick(c);
        break;
    case 0x02: case 0x12: c->al = g_cpu.mem[0x417]; break;
    default: break;
    }
}

/* The lifter turns `int 16h` into a direct call here; honour a hooked vector. */
void bios_int16(CPU *c)
{
    if (((uint16_t *)(c->mem + 0x16 * 4))[1] != STUB_SEG) { call_vector(c, 0x16); recomp_tick(c); return; }
    bios_int16_builtin(c);
}

void mouse_int33(CPU *c) { c->ax = 0; }          /* no mouse */

/* ---- the handlers behind vectors nobody hooked ---------------------------------- */

int bios_builtin(CPU *c, unsigned n)
{
    switch (n) {
    case 0x08: {                                    /* timer: BDA tick, then INT 1Ch */
        uint8_t *m = g_cpu.mem;
        uint32_t t = (uint32_t)(m[0x46C] | m[0x46D] << 8 | m[0x46E] << 16 | (uint32_t)m[0x46F] << 24) + 1;
        if (t >= 0x1800B0) { t = 0; m[0x470] = 1; }  /* midnight */
        memcpy(&m[0x46C], &t, 4);
        call_vector(c, 0x1C);
        return 1;
    }
    case 0x09: int9(); return 1;
    case 0x10: bios_int10(c); return 1;
    case 0x11: c->ax = (uint16_t)(g_cpu.mem[0x410] | g_cpu.mem[0x411] << 8); return 1;
    case 0x12: c->ax = 640; return 1;
    case 0x15: c->flags |= FLAG_CF; c->ah = 0x86; return 1;
    case 0x16: bios_int16_builtin(c); return 1;
    case 0x1A:
        if (c->ah == 0) {
            c->dx = (uint16_t)(g_cpu.mem[0x46C] | g_cpu.mem[0x46D] << 8);
            c->cx = (uint16_t)(g_cpu.mem[0x46E] | g_cpu.mem[0x46F] << 8);
            c->al = g_cpu.mem[0x470]; g_cpu.mem[0x470] = 0;
        }
        return 1;
    case 0x1B: case 0x1C: case 0x23: case 0x24: return 1;
    case 0x21: dos_int21(c); return 1;
    case 0x33: mouse_int33(c); return 1;
    }
    if (n < 8 || (n >= 0x70 && n < 0x78) || (n >= 0x0A && n < 0x10)) return 1;   /* spurious IRQs */
    return 0;
}
