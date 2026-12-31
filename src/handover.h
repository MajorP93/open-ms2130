/* SPDX-License-Identifier: MIT */
#ifndef HANDOVER_H
#define HANDOVER_H

#include <stdint.h>

/* Early handover of the video halves at 2560x1440 with 60 fps (see handover.c). The S boards don't have that mode */
#ifdef BOARD_MS2130S
#define handover_stop() ((void)0)
#else
void handover_start(uint8_t rsc);    /* the video transfer runs, rsc = its resource index */
void handover_stop(void);            /* before that ends, and when anything unusual happens: off until the next start */
void handover_isr(void) __interrupt(3);
#endif

#endif
