/*
 * machine.c - the PC around the CPU: PIC, PIT, keyboard controller, speaker
 * gate, getting interrupts into lifted code, and indirect dispatch.
 *
 * Lifted code runs to completion inside C calls, so nothing can interrupt it
 * the way an IRQ interrupts a real CPU. Instead every loop back-edge counts
 * down a budget (RECOMP_TICK in cpu.h) and recomp_tick() runs here: it works
 * out how much emulated time has passed, delivers the timer interrupts that
 * fell due, then the keyboard's, and gives the host a frame.
 *
 * From the SQ1 / Stunts / Wing Commander recomps' machine.c, cut to what a
 * 1985 PC with a CGA and a speaker needs.
 */
#include "machine.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

CPU g_cpu;
int g_recomp_tick_budget = 1;

/* ---- host clock ------------------------------------------------------------ */

uint64_t host_us(void)
{
#if defined(__3DS__)
    uint64_t port3ds_us(void);
    return port3ds_us();
#elif defined(_WIN32)
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)(c.QuadPart / f.QuadPart * 1000000 + (c.QuadPart % f.QuadPart) * 1000000 / f.QuadPart);
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000;
#endif
}

static uint64_t t_start;
static uint64_t emu_now;              /* PIT ticks, what the guest has been shown */

uint64_t pit_now(void) { return emu_now; }

/* ---- PIC, PIT -------------------------------------------------------------- */

static uint8_t pic_mask[2] = { 0xB8, 0xFF };
static int in_irq;

static uint32_t pit_div[3] = { 65536, 65536, 65536 };
static uint8_t  pit_mode_access[3] = { 3, 3, 3 };
static int      pit_flip[3];
static uint16_t pit_latch[3];
static int      pit_latched[3];
static uint64_t next_t0;
static int      t0_pending;

static uint16_t pit_count(int ch)
{
    uint64_t period = pit_div[ch];
    return (uint16_t)(period - (emu_now % period));
}

/* ---- keyboard controller ---------------------------------------------------- */

static uint8_t kq[256];
static int kq_head, kq_tail;
static uint8_t port60, port61;

void kbd_scancode(uint8_t sc)
{
    int n = (kq_tail + 1) & 255;
    if (n != kq_head) { kq[kq_tail] = sc; kq_tail = n; }
}

/* Text from the host (the 3DS system keyboard, --type): each character as the
 * key presses that make it on a US keyboard, Shift held where it needs one. */
void kbd_type(const char *s)
{
    static const char lo[] = "\0\0331234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./";
    static const char hi[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";
    for (; *s; s++) {
        char c = *s == '\n' ? '\r' : *s;
        int sc = 0, sh = 0;
        if (c == ' ') sc = 0x39;
        for (int i = 1; !sc && i < (int)sizeof lo - 1; i++) {
            if (lo[i] == c) sc = i;
            else if (hi[i] == c) { sc = i; sh = 1; }
        }
        if (!sc) continue;
        if (sh) kbd_scancode(0x2A);
        kbd_scancode((uint8_t)sc); kbd_scancode((uint8_t)(sc | 0x80));
        if (sh) kbd_scancode(0xAA);
    }
}

/* ---- ports ------------------------------------------------------------- */

int machine_port_in(uint16_t port, uint8_t *v)
{
    switch (port) {
    case 0x20: case 0xA0: *v = 0; return 1;
    case 0x21: *v = pic_mask[0]; return 1;
    case 0xA1: *v = pic_mask[1]; return 1;
    case 0x40: case 0x41: case 0x42: {
        int ch = port - 0x40;
        uint16_t c = pit_latched[ch] ? pit_latch[ch] : pit_count(ch);
        int acc = pit_mode_access[ch];
        if (acc == 1) *v = (uint8_t)c;
        else if (acc == 2) *v = (uint8_t)(c >> 8);
        else { *v = pit_flip[ch] ? (uint8_t)(c >> 8) : (uint8_t)c; pit_flip[ch] ^= 1;
               if (!pit_flip[ch]) pit_latched[ch] = 0; }
        return 1;
    }
    case 0x60: *v = port60; return 1;
    case 0x61: {
        static uint8_t refresh;
        refresh ^= 0x10;
        *v = (uint8_t)((port61 & 0x0F) | refresh);
        return 1;
    }
    case 0x64: *v = (uint8_t)(0x14 | (kq_head != kq_tail ? 1 : 0)); return 1;
    case 0x201: *v = 0xFF; return 1;           /* no joystick */
    }
    return 0;
}

int machine_port_out(uint16_t port, uint8_t v)
{
    switch (port) {
    case 0x20: case 0xA0: return 1;            /* EOI: nothing is held in service */
    case 0x21: pic_mask[0] = v; return 1;
    case 0xA1: pic_mask[1] = v; return 1;
    case 0x43: {
        int ch = v >> 6;
        if (ch == 3) return 1;
        if (((v >> 4) & 3) == 0) { pit_latch[ch] = pit_count(ch); pit_latched[ch] = 1; pit_flip[ch] = 0; return 1; }
        pit_mode_access[ch] = (v >> 4) & 3;
        pit_flip[ch] = 0;
        return 1;
    }
    case 0x40: case 0x41: case 0x42: {
        int ch = port - 0x40;
        static uint16_t acc[3];
        int a = pit_mode_access[ch];
        if (a == 1) acc[ch] = (acc[ch] & 0xFF00) | v;
        else if (a == 2) acc[ch] = (uint16_t)((acc[ch] & 0xFF) | v << 8);
        else if (!pit_flip[ch]) { acc[ch] = (acc[ch] & 0xFF00) | v; pit_flip[ch] = 1; return 1; }
        else { acc[ch] = (uint16_t)((acc[ch] & 0xFF) | v << 8); pit_flip[ch] = 0; }
        pit_div[ch] = acc[ch] ? acc[ch] : 65536;
        if (ch == 0) { next_t0 = emu_now + pit_div[0]; trace("[pit] timer 0 at %.1f Hz\n", PIT_HZ / pit_div[0]); }
        if (ch == 2) audio_speaker(port61, (uint16_t)pit_div[2]);
        return 1;
    }
    case 0x60: case 0x64: return 1;
    case 0x61:
        audio_advance(emu_now);                /* the speaker clicks where the write was */
        port61 = v;
        audio_speaker(v, (uint16_t)pit_div[2]);
        return 1;
    case 0x201: return 1;
    }
    return 0;
}

static int warned_ports[0x400];

uint8_t port_in8(CPU *cpu, uint16_t port)
{
    uint8_t v = 0xFF;
    (void)cpu;
    if (video_port_in(port, &v) || machine_port_in(port, &v)) return v;
    if (port < 0x400 && !warned_ports[port]++) trace("[port] in %03X\n", port);
    return 0xFF;
}

void port_out8(CPU *cpu, uint16_t port, uint8_t v)
{
    (void)cpu;
    if (video_port_out(port, v) || machine_port_out(port, v)) return;
    if (port < 0x400 && !warned_ports[port]++) trace("[port] out %03X = %02X\n", port, v);
}

uint16_t port_in16(CPU *cpu, uint16_t port)
{
    return (uint16_t)(port_in8(cpu, port) | port_in8(cpu, (uint16_t)(port + 1)) << 8);
}

void port_out16(CPU *cpu, uint16_t port, uint16_t v)
{
    port_out8(cpu, port, (uint8_t)v);
    port_out8(cpu, (uint16_t)(port + 1), (uint8_t)(v >> 8));
}

/* ---- dispatch ----------------------------------------------------------- */

static void (*lookup(uint16_t seg, uint16_t off))(CPU *)
{
    int32_t lin = ((int32_t)seg - (int32_t)g_load_seg) * 16 + off;
    unsigned lo = 0, hi = g_func_count;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if ((int32_t)g_funcs[mid].addr < lin) lo = mid + 1; else hi = mid;
    }
    return (lo < g_func_count && (int32_t)g_funcs[lo].addr == lin) ? g_funcs[lo].fn : NULL;
}

/* An address the guest jumped to that has no lifted function. Recorded so the
 * next `tools/lift.py` run makes it an entry point. */
static void miss(const char *how, uint16_t seg, uint16_t off)
{
    static uint32_t seen[512]; static int nseen;
    uint32_t key = (uint32_t)seg << 16 | off;
    for (int i = 0; i < nseen; i++) if (seen[i] == key) return;
    if (nseen < 512) seen[nseen++] = key;
    fprintf(stderr, "[miss] %s %04X:%04X (image %05X)\n", how, seg, off,
            (unsigned)(((int32_t)seg - g_load_seg) * 16 + off));
    char p[256]; snprintf(p, sizeof p, "work/%s/misses.txt", g_game_id);
    FILE *f = fopen(p, "a");
    if (f) { fprintf(f, "%04X:%04X\n", seg, off); fclose(f); }
}

/* `jmp far [old]` / `pushf; call far [old]` into the BIOS: chain to the
 * built-in handler and return through its IRET. */
static void stub_iret(CPU *cpu, uint16_t off)
{
    bios_builtin(cpu, off);
    cpu->sp += 4;
    cpu->flags = pop16(cpu);
}

void recomp_dispatch(CPU *cpu, uint16_t seg, uint16_t off)
{
    if (seg == bios_stub_seg()) { stub_iret(cpu, off); return; }
    if (off == 0xFFFF) return;                 /* a popped sentinel: back to the C caller */
    void (*fn)(CPU *) = lookup(seg, off);
    if (fn) fn(cpu); else miss("jmp", seg, off);
}

void dispatch_near(CPU *cpu, uint16_t cs, uint16_t off)
{
    void (*fn)(CPU *) = lookup(cs, off);
    if (fn) fn(cpu); else { miss("call near", cs, off); cpu->sp += 2; }
}

void dispatch_far(CPU *cpu, uint16_t seg, uint16_t off)
{
    if (seg == bios_stub_seg()) { stub_iret(cpu, off); return; }
    void (*fn)(CPU *) = lookup(seg, off);
    if (fn) { fn(cpu); return; }
    /* int86(): the runtime writes `int nn / retf` into data and far-calls it */
    const uint8_t *p = &cpu->mem[((uint32_t)seg * 16 + off) & 0xFFFFF];
    if (p[0] == 0xCD && p[2] == 0xCB) { call_vector(cpu, p[1]); cpu->sp += 4; return; }
    /* Aztec's sysint() builds it on the stack, and puts SS:SP back after the INT:
     * int nn / mov bp,cs / mov ss,bp / mov sp,imm / retf */
    if (p[0] == 0xCD && p[2] == 0x8C && p[3] == 0xCD && p[4] == 0x8E && p[5] == 0xD5 && p[6] == 0xBC && p[9] == 0xCB) {
        call_vector(cpu, p[1]);
        cpu->ss = seg; cpu->sp = (uint16_t)(p[7] | p[8] << 8);
        cpu->sp += 4;
        return;
    }
    fprintf(stderr, "[miss] bytes %02X %02X %02X %02X\n", p[0], p[1], p[2], p[3]);
    miss("call far", seg, off); cpu->sp += 4;
}

/* INT n: whatever the IVT holds, with the frame a real INT pushes. */
void call_vector(CPU *cpu, unsigned vec)
{
    uint8_t *v = &cpu->mem[vec * 4];
    uint16_t off = (uint16_t)(v[0] | v[1] << 8), seg = (uint16_t)(v[2] | v[3] << 8);
    if (seg == bios_stub_seg()) {
        if (!bios_builtin(cpu, off)) trace("[int] no handler for INT %02X\n", vec);
        return;
    }
    void (*fn)(CPU *) = lookup(seg, off);
    if (!fn) { miss("int", seg, off); return; }
    push16(cpu, cpu->flags);
    push16(cpu, seg);
    push16(cpu, 0xFFFF);
    cpu->flags &= ~(FLAG_IF | FLAG_TF);
    fn(cpu);                                   /* its IRET pops the frame */
}

void int_handler(CPU *cpu, unsigned num) { call_vector(cpu, num); }

/* ---- Aztec C's helpers ----------------------------------------------------
 *
 * $csav, the prologue every C function opens with (`mov ax, -locals / call
 * $csav`):  pop bx / push bp / mov bp,sp / add sp,ax / (stack check) /
 * push di / push si / call bx / pop si / pop di / mov sp,bp / pop bp / ret.
 * The body after the call runs as $csav's subroutine. tools/lift.py lifts the
 * body as its own function and has the call site come here instead. */
void aztec_csav(CPU *cpu, void (*body)(CPU *))
{
    cpu->bx = pop16(cpu);                       /* the call site's sentinel */
    push16(cpu, cpu->bp);
    cpu->bp = cpu->sp;
    cpu->sp = (uint16_t)(cpu->sp + cpu->ax);
    if (cpu->sp <= mem_read16(cpu, cpu->ds, 0x000C)) {   /* $csav's stack check */
        fprintf(stderr, "*** Stack Overflow ***\n");
        dos_exit(200);
    }
    push16(cpu, cpu->di);
    push16(cpu, cpu->si);
    push16(cpu, 0xFFFF);                        /* call bx */
    body(cpu);
    cpu->si = pop16(cpu);
    cpu->di = pop16(cpu);
    cpu->sp = cpu->bp;
    cpu->bp = pop16(cpu);
    cpu->sp += 2;                               /* ret, to the C caller */
}

/* $swt, the sparse switch (`mov cx, N / call $swt`, then N-1 case words and
 * N target words, the last the default): pop bx / push di / push es / es = cs
 * / di = bx / bx = cx*2 / repnz scasw / cx = es:[bx+di-4] / pop es / pop di /
 * jmp cx. tools/lift.py follows the call with `jmp cx` over the targets. */
void aztec_swt(CPU *cpu, uint16_t table)
{
    uint16_t cs = (uint16_t)(g_load_seg + g_entry_cs), di = table, n = cpu->cx;
    cpu->sp += 2;                               /* pop bx: the sentinel; the table is known */
    while (cpu->cx) {
        uint16_t w = mem_read16(cpu, cs, di);
        di += 2; cpu->cx--;
        flags_cmp16(cpu, cpu->ax, w);
        if (cpu->ax == w) break;
    }
    cpu->bx = (uint16_t)(n * 2);
    cpu->cx = mem_read16(cpu, cs, (uint16_t)(cpu->bx + di - 4));
}

/* ---- time --------------------------------------------------------------------
 *
 * Windowed, emulated time is the wall clock. Headless it is deterministic:
 * every interrupt poll moves time on by POLL_US, so a run depends on the
 * guest's own progress and never on how busy the host is, and scripted keys
 * and frame grabs land on the same screens every time. */
#define POLL_US 300
static uint64_t virt_us;

uint64_t emu_us(void)
{
    return g_opt.headless && !g_opt.realtime ? virt_us : host_us() - t_start;
}

static void irq(CPU *cpu, int line)
{
    in_irq = 1;
    call_vector(cpu, line < 8 ? 8 + line : 0x70 + line - 8);
    in_irq = 0;
}

static int irq_ok(CPU *cpu, int line)
{
    return !in_irq && (cpu->flags & FLAG_IF) && !(pic_mask[line >> 3] & (1 << (line & 7)));
}

void recomp_tick(CPU *cpu)
{
    static int busy;
    g_recomp_tick_budget = 2000;
    if (busy) return;
    busy = 1;
    virt_us += POLL_US;

    uint64_t target = (uint64_t)((double)emu_us() * (PIT_HZ / 1e6));
    if (target > next_t0 + (uint64_t)(PIT_HZ / 10))
        next_t0 = target - pit_div[0];         /* far behind: drop the backlog */
    while (next_t0 <= target) {
        audio_advance(next_t0);
        emu_now = next_t0;
        next_t0 += pit_div[0];
        t0_pending = 1;
        if (irq_ok(cpu, 0)) { t0_pending = 0; irq(cpu, 0); }
        else break;
    }
    if (t0_pending && irq_ok(cpu, 0)) { t0_pending = 0; irq(cpu, 0); }
    if (target > emu_now) { audio_advance(target); emu_now = target; }

    /* one key byte per poll, as fast as a typist: a scripted burst must not
     * overrun the BIOS buffer the game has not read yet */
    if (kq_head != kq_tail && irq_ok(cpu, 1) && bios_key_count() < 12) {
        port60 = kq[kq_head];
        kq_head = (kq_head + 1) & 255;
        irq(cpu, 1);
    }
    host_frame();
    busy = 0;
}

void machine_init(void)
{
    t_start = host_us();
    next_t0 = pit_div[0];
}

void recomp_div0(const char *what)
{
    fprintf(stderr, "[cpu] divide by zero (%s)\n", what);
    call_vector(&g_cpu, 0);
}

int cpu_lar(CPU *cpu, uint16_t sel, uint16_t *out) { (void)cpu; (void)sel; (void)out; return 0; }
int cpu_lsl(CPU *cpu, uint16_t sel, uint16_t *out) { (void)cpu; (void)sel; (void)out; return 0; }

int cpu_alloc_mem(CPU *cpu)
{
    cpu->mem = (uint8_t *)calloc(1, MEM_SIZE);
    return cpu->mem ? 0 : -1;
}
