/* SPDX-License-Identifier: MIT */
#include "ms2130_regs.h"
#include "restart.h"

/*
 * The segment RSTROM, which the Makefile puts at 0xF800 in every build. Whether the card comes back from this
 * reset depends on two things: the address of these instructions, and the stack pointer, which must be 7 as after
 * a power-up. With only one of the two, some builds left USB and stayed away until a replug. With both, every build
 * tried came back, on an MS2130S and an MS2131S (docs/MS2130S.md). The reason is not known. Don't change
 * anything here without trying it on both cards.
 */
#pragma codeseg RSTROM

/* No interrupts, bank 0 and a fresh stack, like restart_go(). The reset takes effect at once. The loop only runs if
 * there was none, and then the card stays away until a replug: without interrupts there is no watchdog. */
void restart_go_rom(void) __naked {
#ifdef __SDCC
    __asm
        clr     ea
        clr     a
        mov     psw,a
        mov     sp,#7
        mov     dptr,#0
        mov     _BOOT_FROM_RAM,#0
        mov     _CPU_RESET,#1
00001$:
        sjmp    00001$
    __endasm;
#endif
}
