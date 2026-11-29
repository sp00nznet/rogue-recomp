/*
 * host.c - the modern machine's side: a window (Win32 GDI and waveOut on
 * Windows, SDL2 on Linux and macOS, the two screens on a 3DS: src/port3ds.c),
 * the speaker's sound, and the keyboard as raw PC scancodes -- or, with
 * --headless, none of that: frames are composed offscreen and written only
 * when asked (--shot-at, F12). Headless never touches the desktop, so it
 * works over RDP and from CI.
 *
 * Scripted input presses and releases keys at fixed points in emulated time
 * (--keys) or types text (--type), through the same keyboard controller and
 * BIOS a player's keys go through.
 */
#include "machine.h"
#include <ctype.h>
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif

static uint32_t frame[640 * 200];
static int fw = 640, fh = 200;

static void compose(void) { video_compose(frame, &fw, &fh); }

/* ---- WAV out --------------------------------------------------------------- */

static FILE *wav_out;
static uint64_t wav_samples;

static void wav_header(FILE *f, uint32_t frames)
{
    uint32_t data = frames * 2, riff = 36 + data, rate = AUDIO_RATE, br = AUDIO_RATE * 2, fmt = 16;
    uint16_t pcm = 1, ch = 1, ba = 2, bits = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&fmt, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f);
    fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
}

/* --shot-at "ms:file,...": frames at fixed points in emulated time */
static void shots_due(uint64_t now)
{
    static const char *p;
    static int init;
    if (!init) { init = 1; p = g_opt.shots; }
    while (p && *p) {
        double ms; char path[260]; int n = 0;
        if (sscanf(p, "%lf:%259[^,]%n", &ms, path, &n) < 2) { p = NULL; return; }
        if (now < (uint64_t)(ms * PIT_HZ / 1000.0)) return;
        host_snapshot(path);
        p += n; if (*p == ',') p++;
    }
}

/* ---- scripted keys ----------------------------------------------------------- */

typedef struct { uint64_t at; uint16_t sc; uint8_t up; const char *text; } KeyEv;
static KeyEv kev[2048];
static int nkev, kev_i;
static char type_buf[8192];

static int key_by_name(const char *s)
{
    static const struct { const char *n; int sc; } t[] = {
        {"ESC",1},{"ENTER",0x1C},{"SPACE",0x39},{"UP",0x148},{"DOWN",0x150},{"LEFT",0x14B},{"RIGHT",0x14D},
        {"HOME",0x147},{"END",0x14F},{"PGUP",0x149},{"PGDN",0x151},{"INS",0x152},{"DEL",0x153},
        {"KP7",0x47},{"KP8",0x48},{"KP9",0x49},{"KP4",0x4B},{"KP5",0x4C},{"KP6",0x4D},
        {"KP1",0x4F},{"KP2",0x50},{"KP3",0x51},{"KP0",0x52},
        {"CTRL",0x1D},{"ALT",0x38},{"SHIFT",0x2A},{"TAB",0x0F},{"BKSP",0x0E},
        {"F1",0x3B},{"F2",0x3C},{"F3",0x3D},{"F4",0x3E},{"F5",0x3F},{"F6",0x40},{"F7",0x41},{"F8",0x42},
        {"F9",0x43},{"F10",0x44},{NULL,0}};
    static const char lo[] = "\0\0331234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./";
    for (int i = 0; t[i].n; i++) if (!_stricmp(s, t[i].n)) return t[i].sc;
    if (s[0] && !s[1])
        for (int i = 2; i < (int)sizeof lo - 1; i++) if (lo[i] == tolower((unsigned char)s[0])) return i;
    return (int)strtol(s, NULL, 16);
}

/* --keys "ms:KEY[+holdms],..." -- KEY is a name above, one character, or a
 * hex scancode; "S-x" and "C-x" hold Shift or Ctrl around it.
 * --type "ms:text,...": the text typed a character per poll ('_' is a space,
 * '|' is Enter). */
static void keys_parse(void)
{
    const char *p = g_opt.keys;
    while (p && *p && nkev < 2000) {
        char name[32]; double ms; int hold = 80, n = 0;
        if (sscanf(p, "%lf:%31[^,]%n", &ms, name, &n) < 2) break;
        char *h = strchr(name + 1, '+');
        if (h) { *h = 0; hold = atoi(h + 1); }
        uint64_t at = (uint64_t)(ms * PIT_HZ / 1000.0), rel = at + (uint64_t)(hold * PIT_HZ / 1000.0);
        int mod = 0; const char *k = name;
        if ((name[0] == 'S' || name[0] == 'C') && name[1] == '-' && name[2]) { mod = name[0] == 'S' ? 0x2A : 0x1D; k = name + 2; }
        int sc = key_by_name(k);
        if (mod) kev[nkev++] = (KeyEv){ at, (uint16_t)mod, 0, NULL };
        kev[nkev++] = (KeyEv){ at + 1, (uint16_t)sc, 0, NULL };
        kev[nkev++] = (KeyEv){ rel, (uint16_t)sc, 1, NULL };
        if (mod) kev[nkev++] = (KeyEv){ rel + 1, (uint16_t)mod, 1, NULL };
        p += n; if (*p == ',') p++;
    }
    p = g_opt.type;
    char *o = type_buf;
    while (p && *p && nkev < 2040) {
        double ms; int n = 0;
        if (sscanf(p, "%lf:%n", &ms, &n) < 1 || !n) break;
        p += n;
        const char *start = o;
        while (*p && *p != ',' && o < type_buf + sizeof type_buf - 2) {
            *o++ = *p == '_' ? ' ' : *p == '|' ? '\r' : *p; p++;
        }
        *o++ = 0;
        kev[nkev++] = (KeyEv){ (uint64_t)(ms * PIT_HZ / 1000.0), 0, 0, start };
        if (*p == ',') p++;
    }
    for (int i = 1; i < nkev; i++)
        for (int j = i; j > 0 && kev[j].at < kev[j - 1].at; j--) { KeyEv t = kev[j]; kev[j] = kev[j - 1]; kev[j - 1] = t; }
}

static void keys_due(void)
{
    while (kev_i < nkev && kev[kev_i].at <= pit_now()) {
        const KeyEv *e = &kev[kev_i++];
        if (e->text) { kbd_type(e->text); continue; }
        if (e->sc & 0x100) kbd_scancode(0xE0);
        kbd_scancode((uint8_t)((e->sc & 0xFF) | (e->up ? 0x80 : 0)));
    }
}

/* F12: the current frame to screenshots/rogue-NNN.bmp */
static void screenshot_key(void)
{
    char p[256];
    _mkdir("screenshots");
    for (int n = 0; n < 1000; n++) {
        snprintf(p, sizeof p, "screenshots/%s-%03d.bmp", g_game_id, n);
        FILE *f = fopen(p, "rb");
        if (!f) { host_snapshot(p); return; }
        fclose(f);
    }
}

static int quit_req;

/* Where the frame goes in a cw x ch window: 4:3, centred */
static void fit(int cw, int ch, int *x, int *y, int *w, int *h)
{
    *w = cw; *h = cw * 3 / 4;
    if (*h > ch) { *h = ch; *w = ch * 4 / 3; }
    *x = (cw - *w) / 2; *y = (ch - *h) / 2;
}

#if defined(__3DS__)
/* src/port3ds.c: the two screens, the pad, the key bar */
void port3ds_init(void);
void port3ds_frame(const uint32_t *px, int w, int h);
void port3ds_audio(const int16_t *s, int frames);
void port3ds_shutdown(void);
#elif defined(_WIN32)
static HWND wnd;
static BITMAPINFO bmi;

static void toggle_fullscreen(void)
{
    static WINDOWPLACEMENT prev = { sizeof prev };
    DWORD st = GetWindowLong(wnd, GWL_STYLE);
    if (st & WS_OVERLAPPEDWINDOW) {
        MONITORINFO mi = { sizeof mi };
        GetWindowPlacement(wnd, &prev);
        GetMonitorInfo(MonitorFromWindow(wnd, MONITOR_DEFAULTTOPRIMARY), &mi);
        SetWindowLong(wnd, GWL_STYLE, st & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(wnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLong(wnd, GWL_STYLE, st | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(wnd, &prev);
        SetWindowPos(wnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
}

static void paint(HDC dc)
{
    RECT r; GetClientRect(wnd, &r);
    int cw = r.right, ch = r.bottom, x, y, w, h;
    fit(cw, ch, &x, &y, &w, &h);
    PatBlt(dc, 0, 0, cw, y, BLACKNESS); PatBlt(dc, 0, y + h, cw, ch - y - h, BLACKNESS);
    PatBlt(dc, 0, 0, x, ch, BLACKNESS); PatBlt(dc, x + w, 0, cw - x - w, ch, BLACKNESS);
    bmi.bmiHeader.biWidth = fw; bmi.bmiHeader.biHeight = -fh;
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, x, y, w, h, 0, 0, fw, fh, frame, &bmi, DIB_RGB_COLORS, SRCCOPY);
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_CLOSE: quit_req = 1; return 0;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); paint(dc); EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_SYSKEYDOWN: case WM_KEYDOWN: case WM_SYSKEYUP: case WM_KEYUP: {
        int up = (m == WM_KEYUP || m == WM_SYSKEYUP);
        if (wp == VK_RETURN && (lp & (1 << 29))) { if (!up) toggle_fullscreen(); return 0; }
        if (wp == VK_F4 && (lp & (1 << 29))) { quit_req = 1; return 0; }
        if (wp == VK_F12) { if (!up) screenshot_key(); return 0; }
        int sc = (lp >> 16) & 0xFF;
        if (lp & (1 << 24)) kbd_scancode(0xE0);
        kbd_scancode((uint8_t)(sc | (up ? 0x80 : 0)));   /* auto-repeat makes repeated makes, as on a PC */
        return 0;
    }
    case WM_SYSCHAR: return 0;
    }
    return DefWindowProcA(h, m, wp, lp);
}

#define WBUF 8
#define WLEN 1024
static HWAVEOUT wout;
static WAVEHDR whdr[WBUF];
static int16_t wdata[WBUF][WLEN];
static int wfill, wcur;

static void wave_open(void)
{
    WAVEFORMATEX f = { WAVE_FORMAT_PCM, 1, AUDIO_RATE, AUDIO_RATE * 2, 2, 16, 0 };
    if (waveOutOpen(&wout, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { wout = NULL; return; }
    for (int i = 0; i < WBUF; i++) {
        whdr[i].lpData = (LPSTR)wdata[i]; whdr[i].dwBufferLength = WLEN * 2;
        waveOutPrepareHeader(wout, &whdr[i], sizeof whdr[i]);
        whdr[i].dwFlags |= WHDR_DONE;
    }
}

static void wave_push(const int16_t *s, int frames)
{
    while (frames > 0) {
        WAVEHDR *h = &whdr[wcur];
        if (!(h->dwFlags & WHDR_DONE)) return;       /* all queued: drop rather than block */
        int n = WLEN - wfill; if (n > frames) n = frames;
        memcpy(&wdata[wcur][wfill], s, n * 2);
        wfill += n; s += n; frames -= n;
        if (wfill == WLEN) {
            h->dwFlags &= ~WHDR_DONE;
            waveOutWrite(wout, h, sizeof *h);
            wfill = 0; wcur = (wcur + 1) % WBUF;
        }
    }
}
#else
#include <SDL.h>
static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static int tex_w, tex_h;
static SDL_AudioDeviceID adev;

/* SDL's scancodes are USB HID usages; the game wants the PC's set 1.
 * 0x100 marks an E0-prefixed key. */
static int pc_scancode(SDL_Scancode k)
{
    static const uint16_t t[0x64] = {
        [4] = 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,   /* A-M */
        0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C,         /* N-Z */
        0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,                           /* 1-0 */
        0x1C, 0x01, 0x0E, 0x0F, 0x39, 0x0C, 0x0D, 0x1A, 0x1B, 0x2B, 0x2B, 0x27, 0x28, 0x29,   /* Enter.. ` */
        0x33, 0x34, 0x35, 0x3A,                                                               /* , . / Caps */
        0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x57, 0x58,               /* F1-F12 */
        0x137, 0x46, 0, 0x152, 0x147, 0x149, 0x153, 0x14F, 0x151,                             /* PrtSc..PgDn */
        0x14D, 0x14B, 0x150, 0x148,                                                           /* arrows */
        0x45, 0x135, 0x37, 0x4A, 0x4E, 0x11C,                                                 /* keypad */
        0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49, 0x52, 0x53 };
    switch (k) {
    case SDL_SCANCODE_LCTRL:  return 0x1D;
    case SDL_SCANCODE_LSHIFT: return 0x2A;
    case SDL_SCANCODE_LALT:   return 0x38;
    case SDL_SCANCODE_RCTRL:  return 0x11D;
    case SDL_SCANCODE_RSHIFT: return 0x36;
    case SDL_SCANCODE_RALT:   return 0x138;
    default: return (unsigned)k < sizeof t / sizeof t[0] ? t[k] : 0;
    }
}

static void sdl_events(void)
{
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) quit_req = 1;
        if (e.type != SDL_KEYDOWN && e.type != SDL_KEYUP) continue;
        int up = e.type == SDL_KEYUP;
        SDL_Scancode k = e.key.keysym.scancode;
        int alt = (e.key.keysym.mod & KMOD_ALT) != 0;
        if (k == SDL_SCANCODE_RETURN && alt) {
            if (!up) SDL_SetWindowFullscreen(win, (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
            continue;
        }
        if (k == SDL_SCANCODE_F4 && alt) { quit_req = 1; continue; }
        if (k == SDL_SCANCODE_F12) { if (!up) screenshot_key(); continue; }
        int sc = pc_scancode(k);
        if (!sc) continue;
        if (sc & 0x100) kbd_scancode(0xE0);
        kbd_scancode((uint8_t)(sc | (up ? 0x80 : 0)));
    }
}

static void sdl_present(void)
{
    int cw, ch, x, y, w, h;
    if (!tex || fw != tex_w || fh != tex_h) {
        if (tex) SDL_DestroyTexture(tex);
        tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, fw, fh);
        tex_w = fw; tex_h = fh;
    }
    SDL_UpdateTexture(tex, NULL, frame, fw * 4);
    SDL_GetRendererOutputSize(ren, &cw, &ch);
    fit(cw, ch, &x, &y, &w, &h);
    SDL_Rect r = { x, y, w, h };
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, tex, NULL, &r);
    SDL_RenderPresent(ren);
}
#endif

void host_audio(const int16_t *s, int frames)
{
    if (wav_out) { fwrite(s, 2, frames, wav_out); wav_samples += frames; }
    if (g_opt.headless) return;
#if defined(__3DS__)
    port3ds_audio(s, frames);
#elif defined(_WIN32)
    if (wout) wave_push(s, frames);
#else
    if (adev && SDL_GetQueuedAudioSize(adev) < 8 * 1024 * 2) SDL_QueueAudio(adev, s, (uint32_t)frames * 2);
#endif
}

void host_init(void)
{
    keys_parse();
    if (g_opt.wav && (wav_out = fopen(g_opt.wav, "wb")) != NULL) wav_header(wav_out, 0);
    if (g_opt.headless) return;
    int s = g_opt.scale ? g_opt.scale : 2;
#if defined(__3DS__)
    (void)s;
    port3ds_init();
#elif defined(_WIN32)
    WNDCLASSA wc = {0};
    wc.lpfnWndProc = wndproc; wc.hInstance = GetModuleHandle(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.lpszClassName = "rogue";
    wc.hIcon = LoadIcon(GetModuleHandle(NULL), MAKEINTRESOURCE(1));
    RegisterClassA(&wc);
    RECT r = { 0, 0, 320 * s, 240 * s };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    wnd = CreateWindowA("rogue", "Rogue", WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
                        r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    bmi.bmiHeader.biSize = sizeof bmi.bmiHeader;
    bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
    if (g_opt.fullscreen) toggle_fullscreen();
    if (!g_opt.mute) wave_open();
#else
    if (SDL_Init(SDL_INIT_VIDEO | (g_opt.mute ? 0 : SDL_INIT_AUDIO)) != 0) fatal("SDL: %s", SDL_GetError());
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    win = SDL_CreateWindow("Rogue", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 320 * s, 240 * s,
                           SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (g_opt.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    if (!win) fatal("SDL: %s", SDL_GetError());
    ren = SDL_CreateRenderer(win, -1, 0);
    if (!ren) fatal("SDL: %s", SDL_GetError());
    if (!g_opt.mute) {
        SDL_AudioSpec want = { 0 };
        want.freq = AUDIO_RATE; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = 1024;
        adev = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0);
        if (adev) SDL_PauseAudioDevice(adev, 0);
    }
#endif
}

void host_frame(void)
{
    static uint64_t last_present;
    keys_due();
    uint64_t now = pit_now();
    shots_due(now);
    if (g_opt.seconds > 0 && now >= (uint64_t)(g_opt.seconds * PIT_HZ)) dos_exit(0);
    if (g_opt.headless) return;
    if (now - last_present < (uint64_t)(PIT_HZ / 60)) return;
    last_present = now;
#if defined(__3DS__)
    compose();
    port3ds_frame(frame, fw, fh);
#elif defined(_WIN32)
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    if (quit_req) dos_exit(0);
    compose();
    HDC dc = GetDC(wnd); paint(dc); ReleaseDC(wnd, dc);
#else
    sdl_events();
    if (quit_req) dos_exit(0);
    compose();
    sdl_present();
#endif
}

/* The current frame as a BMP, from the guest's own video memory. */
void host_snapshot(const char *path)
{
    size_t n = strlen(path);
    if (n > 4 && !_stricmp(path + n - 4, ".txt")) {   /* the text page as text (tools/conformance.py) */
        FILE *f = fopen(path, "w");
        if (!f) return;
        if (video_mode() > 3) { fprintf(f, "[graphics mode %d]\n", video_mode()); fclose(f); return; }
        int cols = video_cols();
        const uint8_t *t = g_cpu.mem + 0xB8000 + (g_cpu.mem[0x44E] | g_cpu.mem[0x44F] << 8);
        for (int r = 0; r < 25; r++) {
            char line[81]; int k = 0;
            for (int x = 0; x < cols; x++) { uint8_t ch = t[(r * cols + x) * 2]; line[k++] = ch >= 32 && ch < 127 ? (char)ch : ' '; }
            while (k && line[k - 1] == ' ') k--;
            line[k] = 0; fprintf(f, "%s\n", line);
        }
        fclose(f);
        return;
    }
    compose();
    FILE *f = fopen(path, "wb");
    if (!f) return;
    uint32_t sz = 54 + fw * fh * 4, off = 54, hs = 40, zero = 0, img = fw * fh * 4;
    int32_t w = fw, h = -fh; uint16_t planes = 1, bpp = 32;
    fwrite("BM", 1, 2, f); fwrite(&sz, 4, 1, f); fwrite(&zero, 4, 1, f); fwrite(&off, 4, 1, f);
    fwrite(&hs, 4, 1, f); fwrite(&w, 4, 1, f); fwrite(&h, 4, 1, f); fwrite(&planes, 2, 1, f);
    fwrite(&bpp, 2, 1, f); fwrite(&zero, 4, 1, f); fwrite(&img, 4, 1, f);
    fwrite(&zero, 4, 1, f); fwrite(&zero, 4, 1, f); fwrite(&zero, 4, 1, f); fwrite(&zero, 4, 1, f);
    fwrite(frame, 4, fw * fh, f);
    fclose(f);
}

void host_shutdown(void)
{
    if (wav_out) { wav_header(wav_out, (uint32_t)wav_samples); fclose(wav_out); wav_out = NULL; }
#if defined(__3DS__)
    port3ds_shutdown();
#elif defined(_WIN32)
    if (wout) { waveOutReset(wout); waveOutClose(wout); }
    if (wnd) DestroyWindow(wnd);
#else
    if (adev) SDL_CloseAudioDevice(adev);
    if (win) { SDL_DestroyWindow(win); SDL_Quit(); }
#endif
}
