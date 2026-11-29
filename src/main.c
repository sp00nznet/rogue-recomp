/*
 * main.c - boot the lifted game on the PC.
 *
 *   rogue [options] [-- game arguments]      (/r resumes rogue.sav, as RESUME.BAT does)
 *
 *   --data DIR        the game's files: ROGUE.PIC, ROGUE.SCR (default: game)
 *   --save DIR        rogue.sav, rogue.opt, the top ten (default: saves)
 *   --headless        no window, no audio device; time is deterministic
 *   --realtime        headless, but run on the wall clock
 *   --seconds N       quit after N seconds of emulated time
 *   --keys LIST       scripted keys: "ms:KEY[+holdms],..." e.g. "4000:ENTER,6000:S-q"
 *   --type LIST       scripted typing: "ms:text,..." ('_' space, '|' Enter)
 *   --shot-at LIST    frames at emulated times: "ms:file.bmp,..."
 *   --shot FILE.bmp   the last frame, at exit
 *   --wav OUT.wav     the speaker's sound
 *   --mute            silence
 *   --scale N         window size, multiples of 320x240 (default 2)
 *   --fullscreen      start fullscreen (Alt+Enter toggles)
 *   --trace           log DOS and BIOS calls to stderr
 */
#include "machine.h"
#include <setjmp.h>
#include <stdarg.h>
#ifdef _WIN32
#include <direct.h>
#endif

Options g_opt;
extern jmp_buf g_exit_jmp;
extern int g_exit_code;

void trace(const char *fmt, ...)
{
    if (!g_opt.trace) return;
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
}

void fatal(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "error: "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
    va_end(ap);
    exit(1);
}

static void mkdirs(const char *p)
{
    char b[512]; snprintf(b, sizeof b, "%s", p);
    for (char *s = b + 1; *s; s++)
        if (*s == '/' || *s == '\\') { char c = *s; *s = 0; _mkdir(b); *s = c; }
    _mkdir(b);
}

int rogue_main(int argc, char **argv)
{
    static char tail[256];
    const char *shot = NULL;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = (i + 1 < argc) ? argv[i + 1] : NULL;
        if (!strcmp(a, "--data") && v) { g_opt.datadir = v; i++; }
        else if (!strcmp(a, "--save") && v) { g_opt.savedir = v; i++; }
        else if (!strcmp(a, "--headless")) g_opt.headless = 1;
        else if (!strcmp(a, "--seconds") && v) { g_opt.seconds = atof(v); i++; }
        else if (!strcmp(a, "--keys") && v) { g_opt.keys = v; i++; }
        else if (!strcmp(a, "--type") && v) { g_opt.type = v; i++; }
        else if (!strcmp(a, "--shot-at") && v) { g_opt.shots = v; i++; }
        else if (!strcmp(a, "--shot") && v) { shot = v; i++; }
        else if (!strcmp(a, "--wav") && v) { g_opt.wav = v; i++; }
        else if (!strcmp(a, "--mute")) g_opt.mute = 1;
        else if (!strcmp(a, "--trace")) g_opt.trace = 1;
        else if (!strcmp(a, "--scale") && v) { g_opt.scale = atoi(v); i++; }
        else if (!strcmp(a, "--fullscreen")) g_opt.fullscreen = 1;
        else if (!strcmp(a, "--realtime")) g_opt.realtime = 1;
        else if (!strcmp(a, "--")) {
            for (i++; i < argc; i++) {
                if (tail[0]) strncat(tail, " ", sizeof tail - strlen(tail) - 1);
                strncat(tail, argv[i], sizeof tail - strlen(tail) - 1);
            }
        } else { fprintf(stderr, "unknown option %s (see the top of src/main.c)\n", a); return 2; }
    }
    if (!g_opt.datadir) g_opt.datadir = "game";
    if (!g_opt.savedir) g_opt.savedir = "saves";
    g_opt.args = tail;
    mkdirs(g_opt.savedir);

    if (cpu_alloc_mem(&g_cpu) != 0) return 1;
    video_init();
    machine_init();
    host_init();
    dos_boot(&g_cpu);

    if (!setjmp(g_exit_jmp)) {
        uint32_t entry = (uint32_t)g_entry_cs * 16 + g_entry_ip;
        for (unsigned i = 0; i < g_func_count; i++)
            if (g_funcs[i].addr == entry) { g_funcs[i].fn(&g_cpu); break; }
        fprintf(stderr, "[dos] the program returned without exiting\n");
    }
    if (g_opt.trace) {                  /* the text screen at exit */
        int cols = video_cols();
        for (int r = 0; r < 25 && video_mode() <= 3; r++) {
            char line[81]; int n = 0;
            unsigned pg = g_cpu.mem[0x44E] | g_cpu.mem[0x44F] << 8;
            for (int x = 0; x < cols; x++) { uint8_t ch = g_cpu.mem[0xB8000 + pg + (r * cols + x) * 2]; line[n++] = ch >= 32 && ch < 127 ? ch : ' '; }
            while (n && line[n - 1] == ' ') n--;
            line[n] = 0; if (n) fprintf(stderr, "[text] %s\n", line);
        }
    }
    if (shot) host_snapshot(shot);
    host_shutdown();
    return g_exit_code;
}

#ifndef __3DS__
int main(int argc, char **argv) { return rogue_main(argc, argv); }
#endif
