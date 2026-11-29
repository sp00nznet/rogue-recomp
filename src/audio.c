/*
 * audio.c - the PC speaker: PIT channel 2's square wave, gated through port
 * 61h (bits 0 and 1 both set), or port 61h bit 1 toggled by hand with the
 * gate off (a click per edge). Rendered only as far as emulated time has
 * advanced (machine.c calls audio_advance before each timer IRQ and each
 * write to 61h), so a beep lands where the guest made it.
 */
#include "machine.h"

static uint64_t rendered;             /* samples so far */
static int gate;                      /* channel 2 drives the speaker */
static uint16_t divisor = 65535;
static double phase;
static int level;                     /* the speaker cone with the gate off */

/* Bit 1 of 61h flipped by hand, the gate off: Rogue's beep, 300 cycles of
 * `out 61h / loop 50`. Lifted, that loop takes no emulated time, so each edge
 * is played as the half-period it took on the PC it was written for.
 * ponytail: one fixed edge length (a 4.77 MHz 8088's `loop 50`, ~180 us, a
 * 2.8 kHz beep); a second hand-timed sound would want its own. */
#define EDGE_US 180.0
static void edge(int16_t s)
{
    static double carry;
    static int16_t buf[64];
    carry += EDGE_US * AUDIO_RATE / 1e6;
    int n = (int)carry;
    carry -= n;
    for (int i = 0; i < n && i < 64; i++) buf[i] = g_opt.mute ? 0 : s;
    host_audio(buf, n < 64 ? n : 64);
    rendered += n;                    /* time catches up with the sound afterwards */
}

void audio_speaker(uint8_t port61, uint16_t div)
{
    int was = level;
    gate = (port61 & 3) == 3;
    level = (port61 & 3) == 2;
    divisor = div ? div : 65535;
    if (!gate && !(port61 & 1) && level != was) edge(level ? 6000 : -6000);
}

void audio_advance(uint64_t pit_ticks)
{
    uint64_t want = (uint64_t)((double)pit_ticks * AUDIO_RATE / PIT_HZ);
    static int16_t buf[1024];
    int n = 0;
    double step = PIT_HZ / divisor / AUDIO_RATE;    /* cycles per sample */
    if (want > rendered + AUDIO_RATE) rendered = want - AUDIO_RATE;   /* never more than a second behind */
    while (rendered < want) {
        int16_t s = 0;
        /* ponytail: above ~15 kHz a square is inaudible and aliases; play silence */
        if (gate && step < 0.35) { phase += step; if (phase >= 1) phase -= (int)phase; s = phase < 0.5 ? 6000 : -6000; }
        buf[n++] = g_opt.mute ? 0 : s;
        rendered++;
        if (n == 1024) { host_audio(buf, n); n = 0; }
    }
    if (n) host_audio(buf, n);
}
