/* SPDX-License-Identifier: MIT */
#ifndef CODEC_H
#define CODEC_H

#include <stdint.h>

/*
 * MS2131 boards with 3.5 mm jacks: audio codec at I2C address 0x1A, WM8988 register layout.
 * HDMI audio goes to the output jack. As with the stock firmware, the mic jack takes the place of
 * the HDMI audio in the USB stream while P2.1 is high.
 * The I2C pins are the SPI flash's data pins, so only call these from the main loop.
 */
void codec_init(void); /* after video_init() and audio_init() */
void codec_tick(void); /* ~10 Hz */

extern __xdata uint8_t codec_dbg_present; /* 1 = the codec answered at boot */

#endif /* CODEC_H */
