/*
 * lifted.h - what the generated C (work/rogue/gen/) compiles against.
 *
 * The CPU model is pcrecomp's runtime/recomp16/cpu.h, used as-is. Everything
 * the lifted code calls out to -- interrupts, ports, indirect dispatch, and
 * the two Aztec C runtime helpers tools/lift.py rewrites -- is declared here
 * and implemented by the PC in src/.
 */
#pragma once

#define RECOMP_IRQ               /* loops poll the timer and the keyboard */
#include "recomp16/cpu.h"

/* ---- services ---- */
void dos_int21(CPU *cpu);
void bios_int10(CPU *cpu);
void bios_int16(CPU *cpu);
void mouse_int33(CPU *cpu);
void int_handler(CPU *cpu, unsigned num);

uint8_t  port_in8(CPU *cpu, uint16_t port);
uint16_t port_in16(CPU *cpu, uint16_t port);
void     port_out8(CPU *cpu, uint16_t port, uint8_t v);
void     port_out16(CPU *cpu, uint16_t port, uint16_t v);

/* ---- indirect control flow ---- */
void recomp_dispatch(CPU *cpu, uint16_t seg, uint16_t off);   /* jmp: no frame */
void dispatch_near(CPU *cpu, uint16_t cs, uint16_t off);      /* call: 2-byte frame pushed */
void dispatch_far(CPU *cpu, uint16_t seg, uint16_t off);      /* call: 4-byte frame pushed */
void recomp_div0(const char *what);
int  cpu_lar(CPU *cpu, uint16_t sel, uint16_t *out);
int  cpu_lsl(CPU *cpu, uint16_t sel, uint16_t *out);

/* ---- Aztec C's frame and switch helpers (tools/lift.py, src/machine.c) ---- */
void aztec_csav(CPU *cpu, void (*body)(CPU *));
void aztec_swt(CPU *cpu, uint16_t table);

typedef struct { uint32_t addr; void (*fn)(CPU *); } RecompFunc;

/* emitted by tools/lift.py into recomp_dispatch.c */
extern const uint16_t g_load_seg, g_psp_seg;
extern const uint16_t g_entry_cs, g_entry_ip, g_entry_ss, g_entry_sp;
extern const char g_game_id[];
extern const unsigned g_func_count;
extern const RecompFunc g_funcs[];

#ifndef ROGUE_SELFTEST              /* tests/selftest.c builds without a lift */
#include "recomp_all.h"
#endif
