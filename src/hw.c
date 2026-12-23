/* SPDX-License-Identifier: MIT */
#include "hw.h"
#include "ms2130_regs.h"

void run_table(const __code regop_t *t) {
    uint8_t op, v;
    uint16_t reg;
    while ((op = *t++) != 0u) {
        reg = ((uint16_t)(op | 0xC0u) << 8) | *t++;
        v = *t++;
        op &= 0xC0u;
        if (op == 0x40u) {
            v |= XREG(reg);
        } else if (op) {
            v = XREG(reg) & (uint8_t)~v;
            if (op == 0xC0u) v |= *t++;
        }
        XREG(reg) = v;
    }
}

uint8_t reg_wait(uint16_t reg, uint8_t bits) {
    uint16_t t;
    for (t = 50000u; t; t--) {
        if ((XREG(reg) & bits) == bits) return 1u;
    }
    return 0u;
}

uint32_t u32_abs_diff(uint32_t a, uint32_t b) {
    return (a >= b) ? (a - b) : (b - a);
}

void pll_start(uint16_t base, uint8_t bit, uint8_t gate, const __code uint8_t *cfg) {
    uint8_t i;

    REG_PLL_RST  |= bit;
    delay_loops(2000);
    REG_PLL_PWR0 |= bit;
    delay_loops(2000);
    REG_PLL_PWR1 |= bit;
    REG_PLL_RST  &= (uint8_t)~bit;

    XREG(base) |= 0x10;
    XREG(base + 7u) = 0x2C;
    XREG(base + 8u) = 0x90;

    /* Gate the output while updating the dividers */
    XREG(base) &= (uint8_t)~0x01;
    REG_PLL_GATE &= (uint8_t)~gate;
    for (i = 1u; i <= 6u; i++) XREG(base + i) = *cfg++;
    XREG(base + 9u)  = 0x10;
    XREG(base + 10u) = 0x04;

    XREG(base) |= 0x01;
    delay_loops(2000);
    REG_PLL_GATE |= gate;

    reg_wait(base + 11u, 0x01u);
}

/*
 * Assembly, and on the keep-inline list (Makefile): PLLs, SDRAM and the genlock rely on how long this takes, so
 * it must not change with the compiler or with what tools/outline.py shares.
 * Has to stay the last function here: SDCC looks up which registers a function above the caller uses, finds none
 * in assembly, and keeps values in r4..r7 across the call. (Not for one further down or in another file.)
 */
#ifdef __SDCC
static __xdata uint16_t delay_left;

static void delay_store(void) __naked {
    __asm
        mov     a,r6
        movx    @dptr,a
        mov     a,r7
        inc     dptr
        movx    @dptr,a
        ret
    __endasm;
}

void delay_loops(uint16_t n) __naked {
    (void)n;                                 /* in dptr */
    __asm
        mov     r6,dpl
        mov     r7,dph
00001$:
        mov     ar4,r6
        mov     ar5,r7
        dec     r6
        cjne    r6,#0xff,00002$
        dec     r7
00002$:
        mov     dptr,#_delay_left
        lcall   _delay_store
        mov     a,r4
        orl     a,r5
        jz      00003$
        nop
        sjmp    00001$
00003$:
        ret
    __endasm;
}
#else                                        /* host tests */
void delay_loops(uint16_t n) {
    (void)n;
}
#endif
