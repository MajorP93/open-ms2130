/* SPDX-License-Identifier: MIT */
/*
 * Test of open-ms2130-ctl's Windows HID transport with another program on the interface: a
 * simulated stick answers DeviceIoControl, and "the other program" sends its own SET_REPORT
 * right after one of ours, so our GET_REPORT returns its reply. Checks that changes run once,
 * reads are retried until their reply matches, and a lost change is read back, not resent.
 * Build for Windows and run under Wine: make ctl-win-test.
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("FAILED %s:%d: %s\n", __func__, __LINE__, #c); exit(1); } } while (0)

static BOOL WINAPI sim_ioctl(HANDLE, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
#define DeviceIoControl sim_ioctl
#define main ctl_main
#include "../tools/open_ms2130_ctl.c"
#undef main
#undef DeviceIoControl

/* --- the simulated stick (the subset of usb_hid.c the transport needs) --- */
static uint8_t reply[8], staged[256], live_edid[256];
static uint8_t saved_val = SAVED_UNSET, store_ok = 1, last_result, apply_result;
static int sets, applies, saves, intrude_at = -1;
static uint8_t intruder[8];

static void sim_set(const uint8_t *c) {
    memset(reply, 0, 8);
    reply[0] = c[0];
    reply[1] = c[1];
    switch (c[0]) {
    case OP_STATUS: reply[2] = 0x40 + c[1]; break;
    case OP_CONFIG: /* only the saved pillarbox key */
        if (c[1] != (CFG_SAVED | CFG_PILLARBOX)) { reply[3] = 0; break; }
        if (c[2]) { saves++; if (store_ok) saved_val = c[3]; }
        reply[2] = saved_val;
        reply[3] = 1;
        reply[4] = store_ok ? 0 : 2;
        break;
    case OP_EDID:
        if (c[1] == 0x00) { reply[2] = 2; reply[3] = 1; reply[5] = last_result; }
        else if (c[1] == 0x01) { for (int i = 0; i < 5 && c[2] + i < 256; i++) staged[c[2] + i] = c[3 + i]; reply[2] = c[2]; }
        else if (c[1] == 0x02 || c[1] == 0x04) {
            reply[2] = c[2];
            for (int i = 0; i < 5; i++) reply[3 + i] = (c[1] == 0x02 ? live_edid : staged)[(uint8_t)(c[2] + i)];
        } else if (c[1] == 0x03) { applies++; memcpy(live_edid, staged, 256); last_result = apply_result; reply[2] = apply_result; reply[3] = 2; reply[4] = 1; }
        break;
    default: reply[0] = 0; break;
    }
}

static BOOL WINAPI sim_ioctl(HANDLE h, DWORD code, LPVOID in, DWORD in_len, LPVOID out, DWORD out_len,
                             LPDWORD got, LPOVERLAPPED ov) {
    (void)h; (void)out_len; (void)ov;
    uint8_t *b = in;
    CHECK(in_len == 9 && b[0] == HID_REPORT_ID);
    if (code == IOCTL_HID_SET_FEATURE) {
        sim_set(b + 1);
        if (sets++ == intrude_at) sim_set(intruder); /* the other program's SET lands here */
    } else {
        CHECK(code == IOCTL_HID_GET_FEATURE && out == in);
        memcpy(b + 1, reply, 8);
    }
    *got = 9;
    return TRUE;
}

static void reset(int at, const uint8_t other[8]) {
    sets = applies = saves = 0;
    intrude_at = at;
    memcpy(intruder, other, 8);
}

static const uint8_t status4[8] = { OP_STATUS, 4 };

/* EDID save: the other program's status request takes the apply's reply. One apply, result OK. */
static void test_edid_apply_once(void) {
    reset(0, status4);
    CHECK(edid_apply_op(EDID_APPLY_SAVE) == 0);
    CHECK(applies == 1);
    apply_result = 2; /* a failed save is still reported, from the info page's last result */
    reset(0, status4);
    CHECK(edid_apply_op(EDID_APPLY_SAVE) == 3);
    CHECK(applies == 1);
    apply_result = 0;
}

/* Saved setting: written once; read back and confirmed when the value is in place, else unknown */
static void test_setting_once(void) {
    uint8_t v;
    store_ok = 1;
    reset(0, status4);
    CHECK(config_op(CFG_SAVED | CFG_PILLARBOX, 1, 0, &v) == 0 && v == 0);
    CHECK(saves == 1);
    store_ok = 0;
    saved_val = 1;
    reset(0, status4);
    CHECK(config_op(CFG_SAVED | CFG_PILLARBOX, 1, 0, &v) == HID_ERR_UNKNOWN_RESULT);
    CHECK(saves == 1);
    store_ok = 1;
}

/* Reads are retried: status, and EDID reads whose foreign reply has the same sub but another offset */
static void test_reads_retried(void) {
    uint8_t d[6], e[256];
    reset(0, status4);
    CHECK(read_page(0, d) == 0 && d[0] == 0x40);
    for (int i = 0; i < 256; i++) live_edid[i] = (uint8_t)(i * 7);
    uint8_t other[8] = { OP_EDID, 0x02, 200 };
    reset(3, other);
    CHECK(edid_read(0x02, e) == 0);
    CHECK(memcmp(e, live_edid, 256) == 0);
}

/* EDID staging is resent (RAM only) and the upload verifies */
static void test_upload(void) {
    uint8_t e[256];
    for (int i = 0; i < 256; i++) e[i] = (uint8_t)(255 - i);
    reset(10, status4);
    CHECK(edid_upload(e) == 0);
    CHECK(memcmp(staged, e, 256) == 0);
}

int main(void) {
    devh = (HANDLE)1;
    test_edid_apply_once();
    test_setting_once();
    test_reads_retried();
    test_upload();
    printf("ctl_win_test: all passed\n");
    return 0;
}
