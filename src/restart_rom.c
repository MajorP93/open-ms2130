/* SPDX-License-Identifier: MIT */
#include "ms2130_regs.h"
#include "restart.h"

/*
 * The segment RSTROM, which the Makefile puts at 0xF800 in every build. Whether the card comes back from this
 * reset depends on the address of these instructions. Measured on an MS2131S: at 0xCD46 it left USB and
 * stayed away until a replug, in two different builds. At 0xF800 it came back 8 of 8 times, and an MS2130S 5 of 5.
 * The reason is not known. Don't move this without trying it on both cards.
 */
#pragma codeseg RSTROM

/* The reset takes effect at once. The loop only runs if there was none: the watchdog then starts the
 * old firmware again, and the host sees that the card has not changed. */
void restart_go_rom(void) __naked {
#ifdef __SDCC
    __asm
        mov     _BOOT_FROM_RAM,#0
        mov     _CPU_RESET,#1
00001$:
        sjmp    00001$
    __endasm;
#endif
}
