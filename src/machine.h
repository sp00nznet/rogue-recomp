/*
 * machine.h - the PC under the lifted game: shared state between the files in src/.
 * The generated code never includes this; it sees lifted.h only.
 */
#pragma once
#include "lifted.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32                       /* Linux, macOS, 3DS: the few MSVC names, POSIX underneath */
#include <strings.h>
#include <sys/stat.h>
#define _stricmp strcasecmp
#define _mkdir(p) mkdir((p), 0755)
#endif

extern CPU g_cpu;

typedef struct {
    const char *datadir;      /* the game's files (read) */
    const char *savedir;      /* rogue.sav, rogue.opt, the high scores (read+write) */
    int headless;             /* no window: render offscreen */
    double seconds;           /* stop after this long (0 = never) */
    const char *keys;         /* scripted input: "ms:KEY,ms:KEY" */
    const char *type;         /* scripted typing: "ms:text,..." */
    const char *shots;        /* --shot-at "ms:file.bmp,..." */
    const char *wav;          /* --wav out.wav */
    int mute;
    int trace;                /* log DOS and BIOS calls */
    const char *args;         /* game command line tail */
    int scale;                /* window scale factor */
    int fullscreen;
    int realtime;             /* headless, but on the wall clock */
} Options;
extern Options g_opt;

uint64_t host_us(void);
void     trace(const char *fmt, ...);
void     fatal(const char *fmt, ...);

/* dos.c: DOS, the BIOS keyboard and video services */
void dos_boot(CPU *cpu);
void dos_exit(int code);              /* longjmps back to main */
uint16_t bios_stub_seg(void);
int  bios_builtin(CPU *cpu, unsigned num);   /* the BIOS/DOS behind an unhooked vector */
void bios_key_push(uint8_t scan, uint8_t ascii);
int  bios_key_count(void);

/* machine.c: PIC, PIT, keyboard controller, speaker gate, IRQ delivery */
void machine_init(void);
void kbd_scancode(uint8_t sc);        /* from the host: one byte of a make/break */
void kbd_type(const char *text);      /* from the host: characters, as their keys */
int  machine_port_in(uint16_t port, uint8_t *v);
int  machine_port_out(uint16_t port, uint8_t v);
void call_vector(CPU *cpu, unsigned vec);
uint64_t pit_now(void);
uint64_t emu_us(void);
#define PIT_HZ 1193182.0

/* video.c: a CGA (text 40/80, graphics 320x200x4 and 640x200x2) */
void video_init(void);
void video_set_mode(int m);
int  video_mode(void);
int  video_cols(void);
int  video_port_in(uint16_t port, uint8_t *v);
int  video_port_out(uint16_t port, uint8_t v);
void video_compose(uint32_t *out, int *w, int *h);   /* at most 640x200 */

/* audio.c: the PC speaker (PIT channel 2 through port 61h) */
void audio_advance(uint64_t pit_ticks);
void audio_speaker(uint8_t port61, uint16_t divisor);

/* host.c: window or offscreen, input, presentation */
void host_init(void);
void host_frame(void);                /* present + pump, at most once per refresh */
void host_audio(const int16_t *mono, int frames);
void host_snapshot(const char *path);
void host_shutdown(void);
#define AUDIO_RATE 44100
