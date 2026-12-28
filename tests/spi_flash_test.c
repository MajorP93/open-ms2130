/* SPDX-License-Identifier: MIT */
/* Host test for the waits in src/spi_flash.c on the MS2130 and MS2131: a write and an erase end with a flash that
 * gets done, never gets done, answers 0xFF, or whose SPI controller stands still. (The MS2130S has more of them:
 * flash_update_test.c) */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("FAILED %s:%d: %s\n", __func__, __LINE__, #c); exit(1); } } while (0)
#define MS2130_REGS_H /* SFR declarations only SDCC understands */

static enum { WORKS, STUCK, OPEN_BUS, DEAD } flash;
static uint8_t cs = 1, dat, sent, spif, op;
static unsigned pos, busy, commands;            /* busy: status reads until the command is done */
static unsigned long polls;

static uint8_t *cs_pin(void) {                  /* called for each assignment */
    if (!cs && pos && (op == 0x02 || op == 0x20 || op == 0xD8 || op == 0xC7)) { commands++; busy = 1000; }
    pos = 0;
    return &cs;
}
static uint8_t *spif_bit(void) {
    if (sent) {
        sent = 0;
        if (pos++ == 0) op = dat;
        dat = 0xFF;
        if (op == 0x05 && pos == 2) {
            polls++;
            if (flash != OPEN_BUS) dat = (flash == STUCK || busy) ? 3 : 0;
            if (busy) busy--;
        }
        spif = (flash != DEAD);
    }
    return &spif;
}
static uint8_t P2, P3, SPI_CTRL2, SPICFG, SPICON, REG_SPI_MUX;
#define SPI_CS (*cs_pin())
#define SPIDAT (*(sent = 1, &dat))
#define SPIF   (*spif_bit())
void usb_hid_drain_long(void) {}
#include "../src/spi_flash.c"

/* Each command has to return, whatever the flash does */
static void all(unsigned long at_least, unsigned long at_most) {
    static uint8_t page[SPI_PAGE_SIZE];
    for (int i = 0; i < 4; i++) {
        polls = 0; busy = 0; commands = 0;
        if (i == 0) spi_flash_write_page(0x1000, page, sizeof page);
        if (i == 1) spi_flash_sector_erase(0x1000);
        if (i == 2) spi_flash_block_erase(0);
        if (i == 3) spi_flash_chip_erase();
        CHECK(flash != WORKS || commands == 1);
        CHECK(polls >= at_least && polls <= at_most);
        CHECK(cs == 1);
    }
}

int main(void) {
    flash = WORKS;    all(1001, 1001);          /* waits until it is done, and no longer */
    flash = STUCK;    all(500000, 600000);      /* at least the 2 s that a 64 KB erase can take */
    flash = OPEN_BUS; all(100, 1000);
    flash = DEAD;     all(100, 1000);
    printf("spi_flash waits: ok\n");
    return 0;
}
