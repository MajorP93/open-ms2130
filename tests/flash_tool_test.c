/* SPDX-License-Identifier: MIT */
/*
 * tools/open_ms2130_flash.c against simulated cards: libusb is replaced by the functions below.
 * With -DFLASH_SIM_HIDCLASS the tool is built as for Windows, and the test is the HID class
 * driver in between: reports must fit the card's report descriptor, and there are no vendor
 * requests. Every check has to come out the same, over the slow protocol alone.
 */
#include <libusb.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

static uint16_t sim_vid, sim_pid, sim_board;    /* sim_board = what a fast card's firmware is made for */
static int sim_fast, sim_break, sim_erases, sim_writes, sim_last_page;
static uint8_t sim_flash[0x20000], page_buf[256];
static unsigned page_no, page_pos;
static int sim_keep, sim_busy, sim_early;
static int sim_old;         /* open-ms2130 from before it knew the report ID in front */
static int sim_vendor_reqs;

static int sim_s(void) { return sim_vid == 0x345F && (sim_pid == 0x2132 || sim_pid == 1); }
static void sim_erase(void) {
    uint8_t serial[8];
    memcpy(serial, sim_flash + 0xFC40, sizeof serial);
    memset(sim_flash, 0xFF, sizeof sim_flash);
    if (sim_keep) memcpy(sim_flash + 0xFC40, serial, sizeof serial);
    sim_erases++;
}
static int sim_program(unsigned page, const uint8_t *d) {
    if (sim_busy) sim_early++;
    if (sim_break && sim_writes == sim_break) return LIBUSB_ERROR_NO_DEVICE;
    for (unsigned i = 0; i < 256; i++) sim_flash[page * 256 + i] &= d[i];
    sim_writes++;
    sim_last_page = (int)page;
    return 0;
}

static int sim_transfer(libusb_device_handle *h, uint8_t type, uint8_t req, uint16_t value, uint16_t index,
                        unsigned char *d, uint16_t len, unsigned timeout) {
    static uint8_t resp[8];
    (void)h; (void)timeout;
    if (index != 4) return LIBUSB_ERROR_PIPE;
    if ((type & 0x60) == 0x40) {
        sim_vendor_reqs++;
        if (!sim_fast) return LIBUSB_ERROR_PIPE;
        switch (req) {
            case 1:
                if (!sim_s() && value != sim_board) return LIBUSB_ERROR_PIPE;
                sim_erase();
                return 0;
            case 2: { int r = sim_program(value, d); return r ? r : len; }
            case 3: memcpy(d, sim_flash + value * 256, len); return len;
            case 4: memcpy(d, "OF\1\2\0\0\0\0", 8); return 8;
        }
        return LIBUSB_ERROR_PIPE;
    }
    /* the report ID on the S chips, and on open-ms2130 for a host that sends or asks for 9 bytes */
    unsigned id = sim_s() || (sim_fast && len > 8) ? 1 : 0;
    if (sim_old) {                              /* takes the ID for the op code, answers 8 bytes */
        if (type & 0x80) memset(d, 0, len);
        return len;
    }
    if (type & 0x80) {
        if (len < 8 + id) return LIBUSB_ERROR_PIPE;
        memset(d, 0, len);
        d[0] = (uint8_t)id;
        memcpy(d + id, resp, 8);
        return len;
    }
    if (len != 8 + id || (!sim_s() && id && d[0] != 1)) return LIBUSB_ERROR_PIPE;
    d += id;
    if (d[0] == 0xFE) {
        sim_erase();
        if (sim_busy) sim_flash[0xFFFF] = 0; /* first page blank, last page still busy */
    }
    if ((d[0] == 0xF7 || d[0] == 0xF8) && d[1]) {
        page_no = (unsigned)(d[2] << 8 | d[3]);
        page_pos = 0;
        if (d[0] == 0xF7) {
            if (page_no == 255 && sim_busy && !--sim_busy) sim_flash[0xFFFF] = 0xFF;
            memcpy(page_buf, sim_flash + page_no * 256, 256);
        }
    } else if (d[0] == 0xF7) memcpy(resp, page_buf + d[6], 8);
    else if (d[0] == 0xF8) {
        for (unsigned i = 2; i < 8 && page_pos < 256; i++) page_buf[page_pos++] = d[i];
        if (page_pos == 256) { int r = sim_program(page_no, page_buf); if (r) return r; }
    }
    return len;
}

#ifndef FLASH_SIM_HIDCLASS
static struct libusb_interface_descriptor sim_if = { .bInterfaceClass = LIBUSB_CLASS_HID, .bInterfaceNumber = 4 };
static struct libusb_interface sim_ifs = { &sim_if, 1 };
static struct libusb_config_descriptor sim_cfg = { .bNumInterfaces = 1, .interface = &sim_ifs };
static int sim_config(libusb_device *d, struct libusb_config_descriptor **c) { (void)d; *c = &sim_cfg; return 0; }
static ssize_t sim_list(libusb_context *c, libusb_device ***l) {
    static libusb_device *one[2] = { (libusb_device *)&sim_cfg, NULL };
    (void)c; *l = one; return 1;
}
static int sim_desc(libusb_device *d, struct libusb_device_descriptor *dd) {
    (void)d;
    memset(dd, 0, sizeof *dd);
    dd->idVendor = sim_vid; dd->idProduct = sim_pid;
    return 0;
}
static int sim_open(libusb_device *d, libusb_device_handle **h) { *h = (libusb_device_handle *)d; return 0; }
#endif

/* Advance the erase timeout without waiting 15 seconds in the test. */
static int sim_clock(clockid_t id, struct timespec *t) {
    static time_t seconds;
    (void)id;
    t->tv_sec = seconds;
    t->tv_nsec = 0;
    seconds += 5;
    return 0;
}
#define clock_gettime sim_clock
#define libusb_control_transfer sim_transfer
#define libusb_get_active_config_descriptor sim_config
#define libusb_free_config_descriptor(c) (void)(c)
#define libusb_get_device_list sim_list
#define libusb_free_device_list(l, u) (void)(l)
#define libusb_get_device_descriptor sim_desc
#define libusb_open sim_open
#define libusb_close(h) (void)(h)
__attribute__((unused)) static int sim_string(const void *b) { (void)b; return 0; }
#define libusb_get_string_descriptor_ascii(h, i, b, n) sim_string(b)
#define libusb_set_auto_detach_kernel_driver(h, v) (void)(h)
#define libusb_claim_interface(h, i) 0
#define libusb_release_interface(h, i) (void)(h)
#define libusb_init(c) 0
#define libusb_exit(c) (void)0
#define libusb_strerror(e) ((void)(e), "simulated")
#define main flash_main
#include "../tools/open_ms2130_flash.c"
#undef main

#ifdef FLASH_SIM_HIDCLASS
static int sim_bad_reports;

/* What the card's report descriptor says: open-ms2130 and the S chips have report ID 1, the
 * stock firmware and ROM loader of the MS2130 / MS2131 have none */
static uint8_t sim_report_id(void) { return sim_s() || sim_fast || sim_old; }

static int usb_init(void) { return 0; }
static void close_card(void) {}
static const char *usb_strerror(int r) { (void)r; return "simulated"; }

static int open_card(const char *serial) {
    (void)serial;
    if (!find_card(sim_vid, sim_pid, &card)) return -1;
    feat_id = sim_report_id();
    feat_len = 9;
    return 0;
}

/* As hidclass.sys: refuse what does not fit the descriptor, leave a report ID of 0 off the wire */
static int os_feature(int get, uint8_t *b, unsigned len, unsigned timeout) {
    unsigned skip = sim_report_id() ? 0 : 1;
    if (len != 9 || b[0] != sim_report_id()) { sim_bad_reports++; return -87; }
    int r = sim_transfer(NULL, get ? 0xA1 : 0x21, get ? 1 : 9, (uint16_t)(0x0300 | b[0]), 4, b + skip,
                         (uint16_t)(len - skip), timeout);
    return r == (int)(len - skip) ? 0 : r < 0 ? r : ERR_IO;
}
#endif

static int failed;
static FILE *report;
#define CHECK(x) do { if (!(x)) { fprintf(report, "FAILED line %d: %s\n", __LINE__, #x); failed = 1; } } while (0)
static char name[] = "/tmp/flash_tool_testXXXXXX";
static uint8_t file[S_IMAGE_LEN];
static unsigned file_len;

/* An image with a device descriptor for pid (0 = none), as packed by tools/pack_fw.py */
static void make_image(uint16_t pid, int s, unsigned code_len) {
    uint8_t dev[18] = { 18, 1, 0, 2, 0xEF, 2, 1, 64, 0x5F, 0x34, (uint8_t)pid, (uint8_t)(pid >> 8), 0, 0x21, 1, 2, 3, 1 };
    unsigned h = 0, c = 0, n = HEADER_LEN + code_len;
    memset(file, 0xFF, sizeof file);
    for (unsigned i = HEADER_LEN; i < n; i++) file[i] = (uint8_t)(i * 7 + (i >> 8));
    memset(file + 0x800, 0xFF, 0x200);          /* blank pages in between */
    file[0] = 0x3C; file[1] = 0xC3;
    file[2] = (uint8_t)(code_len >> 8); file[3] = (uint8_t)code_len;
    if (s) file[2] = 0x80;
    file[8] = 0x80; file[9] = file[10] = file[11] = 0;
    if (pid) {
        memcpy(file + 0x1234, dev, 18);
        dev[3] = 3; dev[7] = 9;
        memcpy(file + 0x1246, dev, 18);
    }
    for (unsigned i = 2; i < HEADER_LEN; i++) if (i < 0x0C || i > 0x0F) h += file[i];
    for (unsigned i = HEADER_LEN; i < n; i++) c += file[i];
    file[n] = (uint8_t)(h >> 8); file[n + 1] = (uint8_t)h; file[n + 2] = (uint8_t)(c >> 8); file[n + 3] = (uint8_t)c;
    file_len = n + 4;
}

static void make_card(uint16_t vid, uint16_t pid, int fast) {
    sim_vid = vid; sim_pid = sim_board = pid; sim_fast = fast;
    sim_keep = sim_busy = sim_early = sim_old = 0;
    sim_break = sim_erases = sim_writes = 0;
    memset(sim_flash, 0x55, sizeof sim_flash);
}

static int run(const char *board, const char *flag) {
    char *argv[8] = { (char *)"flash" };
    int argc = 1;
    FILE *f = fopen(name, "wb");
    fwrite(file, 1, file_len, f);
    fclose(f);
    if (board) { argv[argc++] = (char *)"-b"; argv[argc++] = (char *)board; }
    if (flag) argv[argc++] = (char *)flag;
    argv[argc++] = name;
#ifndef FLASH_SIM_HIDCLASS
    devh = NULL;
#endif
    optind = 1;
    return flash_main(argc, argv);
}

#ifdef FLASH_SIM_HIDCLASS
static uint8_t backup_data[FLASH_LEN + 1];
static size_t backup_len;

/* -r to a file that is not there yet; backup_len = 0 when none was made */
static int backup(void) {
    char *argv[] = { (char *)"flash", (char *)"-r", name };
    FILE *f;
    remove(name);
    optind = 1;
    int r = flash_main(3, argv);
    backup_len = 0;
    if ((f = fopen(name, "rb"))) {
        backup_len = fread(backup_data, 1, sizeof backup_data, f);
        fclose(f);
    }
    return r;
}
#endif

#define UNTOUCHED() (sim_erases == 0 && sim_writes == 0)
#define WRITTEN()   (sim_erases == 1 && !memcmp(sim_flash, file, file_len))

int main(void) {
    static const uint16_t pids[3] = { 0x2130, 0x2131, 0x2132 };
    static const char *const names[3] = { "ms2130", "ms2131", "ms2130s" };
    int fd = mkstemp(name);
    report = fdopen(dup(1), "w");           /* the tool's own messages are not shown */
    if (fd < 0 || !report || !freopen("/dev/null", "w", stdout) || !freopen("/dev/null", "w", stderr)) return 1;
    close(fd);

    for (int im = 0; im < 3; im++) for (int fast = 0; fast < 2; fast++) {
        make_image(pids[im], im == 2, im == 2 ? 0x18000 : 0xD0A2);
        for (int c = 0; c < 3; c++) {           /* every image on every card */
            make_card(VID, pids[c], fast);
            CHECK(run(NULL, NULL) == (im != c));
            CHECK(im == c ? WRITTEN() : UNTOUCHED());
            if (im == c) CHECK(sim_last_page == (c == 2 ? (int)((file_len - 1) / PAGE) : 0));
        }
        for (int b = 0; b < 3; b++) {           /* -b never overrules what the image says */
            make_card(VID, pids[im], fast);
            CHECK(run(names[b], NULL) == (b != im));
            CHECK(b == im ? WRITTEN() : UNTOUCHED());
        }
        for (int rom = 0; rom < 2; rom++) {     /* the ROM loaders don't know their board */
            make_card(rom ? VID : 0x534D, rom ? 0x0001 : 0x2130, 0);
            CHECK(run(NULL, NULL) == 1 && UNTOUCHED());
            CHECK(run(names[im], NULL) == (rom != (im == 2)));
            CHECK(rom == (im == 2) ? WRITTEN() : UNTOUCHED());
        }
    }

    /* an MS2131 that got MS2130 firmware: back with -b, which its firmware would refuse */
    make_image(0x2131, 0, 0xD0A2);
    make_card(VID, 0x2130, 1);
    CHECK(run(NULL, NULL) == 1 && UNTOUCHED());
    CHECK(run("ms2131", NULL) == 0 && WRITTEN());

    /* an image without a known USB ID needs -b, a foreign one is always refused */
    make_image(0, 0, 0xD0A2);
    make_card(VID, 0x2130, 1);
    CHECK(run(NULL, NULL) == 1 && UNTOUCHED());
    CHECK(run("ms2130", NULL) == 0 && WRITTEN());
    make_image(0x2133, 0, 0xD0A2);
    make_card(VID, 0x2130, 1);
    CHECK(run("ms2130", NULL) == 1 && UNTOUCHED());

    /* damaged and cut images */
    make_image(0x2130, 0, 0xD0A2);
    file[0x3000] ^= 1;
    CHECK(run(NULL, NULL) == 1 && UNTOUCHED());
    file[0x3000] ^= 1;
    file_len--;
    CHECK(run(NULL, NULL) == 1 && UNTOUCHED());
    make_image(0x2132, 1, 0x18000);
    file_len = 0x10000;
    CHECK(run(NULL, NULL) == 1 && UNTOUCHED());

    /* a broken update leaves no header; -v and a second try work */
    make_image(0x2130, 0, 0xD0A2);
    make_card(VID, 0x2130, 1);
    sim_break = 100;
    CHECK(run(NULL, NULL) == 1 && sim_flash[0] == 0xFF);
    CHECK(run(NULL, "-v") == 1);
    sim_break = 0;
    CHECK(run(NULL, NULL) == 0 && !memcmp(sim_flash, file, file_len));
    CHECK(run(NULL, "-v") == 0 && run(NULL, "-c") == 0);

    /* the MS2131's serial number survives an erase of the whole chip */
    for (int fast = 0; fast < 2; fast++) {
        static const uint8_t sn[8] = { 1, 2, 3, 4, 5, 6, 7, 9 };
        make_image(0x2131, 0, 0xD0A2);
        make_card(VID, 0x2131, fast);
        memcpy(sim_flash + SERIAL_ADDR, sn, 8);
        CHECK(run(NULL, NULL) == 0 && WRITTEN() && !memcmp(sim_flash + SERIAL_ADDR, sn, 8));
        CHECK(sim_flash[SERIAL_ADDR - 1] == 0xFF && sim_flash[SERIAL_ADDR + 8] == 0xFF);
    }
    /* A donor backup must not replace the destination serial or shorten verification. */
    for (int fast = 0; fast < 2; fast++) for (int keep = 0; keep < 2; keep++) {
        static const uint8_t sn[8] = { 9, 8, 7, 6, 5, 4, 3, 2 };
        make_image(0x2131, 0, 0xD0A2);
        file_len = FLASH_LEN;
        memset(file + SERIAL_ADDR, 1, 8);
        file[SERIAL_ADDR - 1] = 0x42;
        file[FLASH_LEN - 1] = 0xA5;
        make_card(VID, 0x2131, fast);
        sim_keep = keep;
        memcpy(sim_flash + SERIAL_ADDR, sn, 8);
        CHECK(run(NULL, NULL) == 0);
        CHECK(!memcmp(sim_flash + SERIAL_ADDR, sn, 8));
        CHECK(run(NULL, "-v") == 1);   /* standalone verification is byte-exact */
        memcpy(file + SERIAL_ADDR, sn, 8);
        CHECK(WRITTEN() && run(NULL, "-v") == 0);

        make_card(VID, 0x2131, fast);
        memset(sim_flash + SERIAL_ADDR, 0xFF, 8);
        CHECK(run(NULL, NULL) == 0 && WRITTEN()); /* restore a missing serial */

        make_image(0x2131, 0, 0xFD00);
        make_card(VID, 0x2131, fast);
        memcpy(sim_flash + SERIAL_ADDR, sn, 8);
        CHECK(run(NULL, NULL) == 1 && UNTOUCHED()); /* serial overlaps checksummed code */
    }

    make_image(0x2130, 0, 0xD0A2);
    make_card(VID, 0x2130, 0);
    sim_busy = 2;
    CHECK(run(NULL, NULL) == 0 && !sim_busy && !sim_early && WRITTEN());
    make_card(VID, 0x2130, 0);
    sim_busy = 100;
    CHECK(run(NULL, NULL) == 1 && sim_erases == 1 && sim_writes == 0);
    make_card(VID, 0x2130, 0);
    sim_break = 100;
    CHECK(run(NULL, NULL) == 1 && sim_flash[0] == 0xFF);

#ifdef FLASH_SIM_HIDCLASS
    /* all of the above went through reports the driver accepts, and nothing else */
    CHECK(!sim_bad_reports && !sim_vendor_reqs);

    /* firmware that can't be reached through the driver: no erase, no backup of zeros */
    make_image(0x2130, 0, 0xD0A2);
    make_card(VID, 0x2130, 0);
    sim_old = 1;
    CHECK(run(NULL, NULL) == 1 && UNTOUCHED());
    CHECK(run(NULL, "-v") == 1 && UNTOUCHED());
    CHECK(backup() == 1 && !backup_len);
    /* a backup comes out whole, and never goes over an existing file */
    make_card(VID, 0x2131, 1);
    CHECK(backup() == 0 && backup_len == FLASH_LEN && !memcmp(backup_data, sim_flash, FLASH_LEN));
    optind = 1;
    CHECK(flash_main(3, (char *[]){ (char *)"flash", (char *)"-r", name }) == 1);
    CHECK(!sim_bad_reports && !sim_vendor_reqs);
#else
    CHECK(sim_vendor_reqs);
#endif
    remove(name);
    if (!failed) fputs(HID_ONLY ? "flash tool, HID only: all tests passed\n" : "flash tool: all tests passed\n", report);
    return failed;
}
