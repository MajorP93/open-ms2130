/* SPDX-License-Identifier: MIT */
/*
 * How the Windows build of tools/open_ms2130_flash.c chooses its card: the tool's own _WIN32
 * code, compiled on Linux against the few declarations in tests/fakewin, with this file as
 * SetupAPI, hid.dll and the kernel. It lists HID interfaces whose queries can be made to fail
 * one by one. A card that is there but does not answer must stop the choice: nothing is
 * opened for writing unless it is certain which card that is.
 */
#define _WIN32 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <wchar.h>

/* every block the tool allocates must come back */
static int sim_allocs;
static void *sim_malloc(size_t n) { void *p = malloc(n); if (p) sim_allocs++; return p; }
static void *sim_calloc(size_t n, size_t size) { void *p = calloc(n, size); if (p) sim_allocs++; return p; }
static void sim_free(void *p) { if (p) sim_allocs--; free(p); }

#define malloc sim_malloc
#define calloc sim_calloc
#define free sim_free
#define main flash_main
#include "../tools/open_ms2130_flash.c"
#undef main
#undef malloc
#undef calloc
#undef free
#undef strcasecmp       /* the tool made it _stricmp, which is below */

static int failed;
static FILE *report;
#define CHECK(x) do { if (!(x)) { fprintf(report, "FAILED line %d: %s\n", __LINE__, #x); failed = 1; } } while (0)

/* --- the HID interfaces Windows has --- */
struct sim_dev {
    const wchar_t *path;
    uint16_t vid, pid;
    const wchar_t *mf, *product, *serial;
    USHORT feat_len;            /* FeatureReportByteLength: the ID byte and the data, 0 = no feature report */
    USHORT nvalue, nbutton;
    uint8_t report_id;
    int no_create, no_attr, no_pp, no_caps, no_serial; /* the query that fails */
    NTSTATUS list_status;       /* what the value / button caps lists return, 0 = as Windows */
    int busy;                   /* another program has it open */
};
static struct sim_dev devs[8];
static unsigned ndevs;
static int enum_fails_at = -1;  /* the listing breaks at this index */
static int mutex_taken;         /* another open-ms2130 program holds the lock */

enum { H_DEV, H_MUTEX, H_EVENT };
struct sim_handle { int kind; struct sim_dev *dev; };
struct fake_preparsed { struct sim_dev *dev; };

static DWORD last_err;
static int handles, preparsed, sets, rw_opens;
static unsigned sent_len;
static uint8_t sent_id;
static char mutex_name[64];

static HANDLE new_handle(int kind, struct sim_dev *dev) {
    struct sim_handle *h = malloc(sizeof *h);
    if (!h) exit(2);
    h->kind = kind;
    h->dev = dev;
    handles++;
    return h;
}
static struct sim_dev *dev_of(HANDLE h) {
    CHECK(h && h != INVALID_HANDLE_VALUE && ((struct sim_handle *)h)->kind == H_DEV);
    return ((struct sim_handle *)h)->dev;
}

DWORD GetLastError(void) { return last_err; }

HANDLE CreateFileW(const WCHAR *path, DWORD access, DWORD share, void *sec, DWORD how, DWORD flags, HANDLE tmpl) {
    (void)sec; (void)tmpl;
    CHECK(how == OPEN_EXISTING);
    for (unsigned i = 0; i < ndevs; i++) {
        if (wcscmp(path, devs[i].path)) continue;
        if (devs[i].no_create) break;
        if (access) {           /* the open for reports: alone on the interface */
            rw_opens++;
            CHECK(access == (GENERIC_READ | GENERIC_WRITE) && share == 0 && flags == FILE_FLAG_OVERLAPPED);
            if (devs[i].busy) { last_err = ERROR_SHARING_VIOLATION; return INVALID_HANDLE_VALUE; }
        }
        return new_handle(H_DEV, &devs[i]);
    }
    last_err = ERROR_GEN_FAILURE;
    return INVALID_HANDLE_VALUE;
}

BOOL CloseHandle(HANDLE h) {
    CHECK(h && h != INVALID_HANDLE_VALUE);
    handles--;
    free(h);
    return TRUE;
}

BOOL DeviceIoControl(HANDLE h, DWORD code, LPVOID in, DWORD in_len, LPVOID out, DWORD out_len, LPDWORD got, LPOVERLAPPED ov) {
    (void)code; (void)out; (void)out_len; (void)ov;
    struct sim_dev *d = dev_of(h);
    sent_len = in_len;
    sent_id = *(uint8_t *)in;
    if (in_len != d->feat_len || sent_id != d->report_id) { last_err = ERROR_INVALID_PARAMETER; return FALSE; }
    *got = in_len;
    return TRUE;
}
BOOL GetOverlappedResult(HANDLE h, LPOVERLAPPED ov, LPDWORD got, BOOL wait) { (void)h; (void)ov; (void)got; (void)wait; return TRUE; }
BOOL CancelIoEx(HANDLE h, LPOVERLAPPED ov) { (void)h; (void)ov; return TRUE; }
HANDLE CreateEventW(void *sec, BOOL manual, BOOL set, const WCHAR *name) {
    (void)sec; (void)manual; (void)set; (void)name;
    return new_handle(H_EVENT, NULL);
}
HANDLE CreateMutexA(void *sec, BOOL owned, const char *name) {
    (void)sec; (void)owned;
    snprintf(mutex_name, sizeof mutex_name, "%s", name);
    return new_handle(H_MUTEX, NULL);
}
BOOL ReleaseMutex(HANDLE h) { CHECK(((struct sim_handle *)h)->kind == H_MUTEX); return TRUE; }
DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    (void)ms;
    return ((struct sim_handle *)h)->kind == H_MUTEX && mutex_taken ? WAIT_TIMEOUT : WAIT_OBJECT_0;
}
void Sleep(DWORD ms) { (void)ms; }
BOOL QueryPerformanceCounter(LARGE_INTEGER *t) { t->QuadPart = 0; return TRUE; }
BOOL QueryPerformanceFrequency(LARGE_INTEGER *f) { f->QuadPart = 1; return TRUE; }
DWORD FormatMessageA(DWORD flags, const void *src, DWORD id, DWORD lang, char *buf, DWORD n, void *args) {
    (void)flags; (void)src; (void)id; (void)lang; (void)buf; (void)n; (void)args;
    return 0;
}
int WideCharToMultiByte(unsigned cp, DWORD flags, const WCHAR *w, int wn, char *out, int n, const char *def, BOOL *used) {
    (void)flags; (void)def; (void)used;
    size_t len = wcslen(w) + 1;
    CHECK(cp == CP_UTF8 && wn == -1);
    if (n < 0 || len > (size_t)n) return 0;
    for (size_t i = 0; i < len; i++) out[i] = (char)w[i];   /* the test's strings are ASCII */
    return (int)len;
}
int _stricmp(const char *a, const char *b) { return strcasecmp(a, b); }

HDEVINFO SetupDiGetClassDevsW(const GUID *guid, const WCHAR *enumerator, HANDLE parent, DWORD flags) {
    (void)guid; (void)enumerator; (void)parent;
    CHECK(flags == (DIGCF_PRESENT | DIGCF_DEVICEINTERFACE));
    sets++;
    return devs;
}
BOOL SetupDiEnumDeviceInterfaces(HDEVINFO set, void *info, const GUID *guid, DWORD index, SP_DEVICE_INTERFACE_DATA *ifd) {
    (void)info; (void)guid;
    CHECK(set == devs && ifd->cbSize == sizeof *ifd);
    if ((int)index == enum_fails_at) { last_err = ERROR_GEN_FAILURE; return FALSE; }
    if (index >= ndevs) { last_err = ERROR_NO_MORE_ITEMS; return FALSE; }
    ifd->Reserved = index;
    return TRUE;
}
BOOL SetupDiGetDeviceInterfaceDetailW(HDEVINFO set, SP_DEVICE_INTERFACE_DATA *ifd, SP_DEVICE_INTERFACE_DETAIL_DATA_W *d,
                                      DWORD size, DWORD *need, void *info) {
    (void)set; (void)info;
    const wchar_t *path = devs[ifd->Reserved].path;
    size_t bytes = (wcslen(path) + 1) * sizeof *path;
    size_t all = offsetof(SP_DEVICE_INTERFACE_DETAIL_DATA_W, DevicePath) + bytes;
    if (need) *need = (DWORD)all;
    if (!d || size < all) { last_err = ERROR_INSUFFICIENT_BUFFER; return FALSE; }
    CHECK(d->cbSize == sizeof *d);
    memcpy((char *)d + offsetof(SP_DEVICE_INTERFACE_DETAIL_DATA_W, DevicePath), path, bytes);
    return TRUE;
}
BOOL SetupDiDestroyDeviceInfoList(HDEVINFO set) { CHECK(set == devs); sets--; return TRUE; }

void HidD_GetHidGuid(GUID *guid) { memset(guid, 0x4D, sizeof *guid); }
BOOLEAN HidD_GetAttributes(HANDLE h, HIDD_ATTRIBUTES *a) {
    struct sim_dev *d = dev_of(h);
    CHECK(a->Size == sizeof *a);
    if (d->no_attr) return FALSE;
    a->VendorID = d->vid;
    a->ProductID = d->pid;
    return TRUE;
}
BOOLEAN HidD_GetPreparsedData(HANDLE h, PHIDP_PREPARSED_DATA *pp) {
    struct sim_dev *d = dev_of(h);
    if (d->no_pp) return FALSE;
    if (!(*pp = malloc(sizeof **pp))) exit(2);
    (*pp)->dev = d;
    preparsed++;
    return TRUE;
}
BOOLEAN HidD_FreePreparsedData(PHIDP_PREPARSED_DATA pp) { preparsed--; free(pp); return TRUE; }

static BOOLEAN get_string(const wchar_t *s, void *buf, ULONG len) {
    if (!s || (wcslen(s) + 1) * sizeof *s > len) return FALSE;
    memcpy(buf, s, (wcslen(s) + 1) * sizeof *s);
    return TRUE;
}
BOOLEAN HidD_GetManufacturerString(HANDLE h, void *buf, ULONG len) { return get_string(dev_of(h)->mf, buf, len); }
BOOLEAN HidD_GetProductString(HANDLE h, void *buf, ULONG len) { return get_string(dev_of(h)->product, buf, len); }
BOOLEAN HidD_GetSerialNumberString(HANDLE h, void *buf, ULONG len) {
    if (dev_of(h)->no_serial) return FALSE;
    return get_string(dev_of(h)->serial, buf, len);
}

NTSTATUS HidP_GetCaps(PHIDP_PREPARSED_DATA pp, HIDP_CAPS *caps) {
    if (pp->dev->no_caps) return HIDP_STATUS_INVALID_PREPARSED_DATA;
    memset(caps, 0, sizeof *caps);
    caps->UsagePage = 0xFF00;
    caps->FeatureReportByteLength = pp->dev->feat_len;
    caps->NumberFeatureValueCaps = pp->dev->nvalue;
    caps->NumberFeatureButtonCaps = pp->dev->nbutton;
    return HIDP_STATUS_SUCCESS;
}
/* As Windows: fills what fits, and only calls it a success when that is all of them */
static NTSTATUS list_caps(struct sim_dev *d, HIDP_VALUE_CAPS *v, USHORT *n, USHORT have) {
    USHORT fit = *n < have ? *n : have;
    CHECK(have);
    for (USHORT i = 0; i < fit; i++) {
        memset(&v[i], 0, sizeof v[i]);
        v[i].ReportID = d->report_id;
    }
    if (d->list_status) return d->list_status;
    if (*n < have) return HIDP_STATUS_BUFFER_TOO_SMALL;
    *n = have;
    return HIDP_STATUS_SUCCESS;
}
NTSTATUS HidP_GetValueCaps(HIDP_REPORT_TYPE type, HIDP_VALUE_CAPS *v, USHORT *n, PHIDP_PREPARSED_DATA pp) {
    CHECK(type == HidP_Feature);
    return list_caps(pp->dev, v, n, pp->dev->nvalue);
}
NTSTATUS HidP_GetButtonCaps(HIDP_REPORT_TYPE type, HIDP_BUTTON_CAPS *b, USHORT *n, PHIDP_PREPARSED_DATA pp) {
    CHECK(type == HidP_Feature);
    return list_caps(pp->dev, b, n, pp->dev->nbutton);
}

/* --- the cases --- */
#define P_2131   L"\\\\?\\hid#vid_345f&pid_2131&mi_04#7&1a2b3c4d&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}"
#define P_2131B  L"\\\\?\\hid#vid_345f&pid_2131&mi_04#7&2b3c4d5e&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}"
#define P_2130   L"\\\\?\\hid#vid_345f&pid_2130&mi_04#7&3c4d5e6f&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}"
#define P_2130B  L"\\\\?\\HID#VID_345F&PID_2130&MI_04#7&4d5e6f70&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}"
#define P_COL2   L"\\\\?\\hid#vid_345f&pid_2131&mi_04&col02#7&1a2b3c4d&0&0001#{4d1e55b2-f16f-11cf-88cb-001111000030}"
#define P_ROM    L"\\\\?\\hid#vid_534d&pid_2130#6&5e6f7081&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}"
#define P_MOUSE  L"\\\\?\\hid#vid_046d&pid_c52b&mi_01#8&6f708192&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}"
#define P_SHORT  L"\\\\?\\hid#vid_345f&pid_21"

static char tmp[] = "/tmp/flash_win_select_testXXXXXX";
static char said[1024];

/* An interface as open-ms2130 has it: report ID 1 in front of 8 bytes, one value cap */
static struct sim_dev *add(const wchar_t *path, uint16_t vid, uint16_t pid, const wchar_t *serial) {
    struct sim_dev *d = &devs[ndevs++];
    memset(d, 0, sizeof *d);
    d->path = path; d->vid = vid; d->pid = pid; d->serial = serial;
    d->mf = L"MacroSilicon"; d->product = L"USB3 Video";
    d->feat_len = 9; d->nvalue = 1; d->report_id = 1;
    return d;
}

/* open_card with what it printed in `said`; whatever comes out, nothing may be left behind */
static int try_open(const char *serial) {
    FILE *f;
    size_t n = 0;
    close_card();               /* what an earlier try that should have failed left open */
    handles = rw_opens = 0;
    if (!freopen(tmp, "w", stderr)) exit(2);
    int r = open_card(serial);
    fflush(stderr);
    if ((f = fopen(tmp, "r"))) { n = fread(said, 1, sizeof said - 1, f); fclose(f); }
    said[n] = 0;
    CHECK(r == 0 || r == -1);
    CHECK(!sim_allocs && !preparsed && !sets);
    CHECK(handles == (r ? 0 : 2));              /* the card and its lock, or nothing */
    CHECK((r != 0) == (devh == INVALID_HANDLE_VALUE));
    return r;
}
static struct sim_dev *opened(void) { return devh == INVALID_HANDLE_VALUE ? NULL : dev_of(devh); }
static void done(void) {
    close_card();
    CHECK(!handles && devh == INVALID_HANDLE_VALUE);
    ndevs = 0;
    enum_fails_at = -1;
    mutex_taken = 0;
}

#define SAID(s)    (strstr(said, s) != NULL)
/* refused before any open for writing, with the message for it */
#define UNSURE(r)  ((r) == -1 && !rw_opens && SAID("Nothing was opened") && !SAID("Several") && !SAID("No matching"))
#define NONE(r)    ((r) == -1 && !rw_opens && SAID("No matching card"))
#define SEVERAL(r) ((r) == -1 && !rw_opens && SAID("Several cards match"))

int main(void) {
    static const uint8_t cmd[8] = { 0xB5 };
    struct sim_dev *a, *b;
    int fd = mkstemp(tmp);
    report = fdopen(dup(1), "w");               /* the tool's own messages are not shown */
    if (fd < 0 || !report) return 1;
    close(fd);

    /* one card with open-ms2130: report ID 1, 9 bytes */
    a = add(P_2131, VID, 0x2131, L"20250001");
    CHECK(try_open(NULL) == 0 && opened() == a && rw_opens == 1);
    CHECK(feat_id == 1 && feat_len == 9 && card.board && card.board->pid == 0x2131 && !card.s);
    CHECK(SAID("MS2131: MacroSilicon USB3 Video"));
    CHECK(!strncmp(mutex_name, "Local\\open-ms2130-hid-", 22) && strlen(mutex_name) == 38);
    CHECK(hid_set(cmd, TIMEOUT) == 0 && sent_len == 9 && sent_id == 1);
    done();

    /* stock firmware: no report IDs, Windows still wants 9 bytes with a 0 in front */
    a = add(P_2130, VID, 0x2130, NULL);
    a->report_id = 0;
    CHECK(try_open(NULL) == 0 && opened() == a && feat_id == 0 && feat_len == 9 && card.board->pid == 0x2130);
    CHECK(hid_set(cmd, TIMEOUT) == 0 && sent_len == 9 && sent_id == 0);
    done();

    /* the ROM loader, a report made of buttons, one of padding only, a longer one */
    a = add(P_ROM, 0x534D, 0x2130, NULL);
    a->report_id = 0;
    CHECK(try_open(NULL) == 0 && opened() == a && !card.board && SAID("ROM loader"));
    done();
    a = add(P_2131, VID, 0x2131, NULL);
    a->nvalue = 0; a->nbutton = 3; a->report_id = 1;
    CHECK(try_open(NULL) == 0 && opened() == a && feat_id == 1 && feat_len == 9);
    done();
    a = add(P_2131, VID, 0x2131, NULL);
    a->nvalue = 0; a->report_id = 0;
    CHECK(try_open(NULL) == 0 && opened() == a && feat_id == 0 && feat_len == 9);
    done();
    a = add(P_2131, VID, 0x2131, NULL);
    a->feat_len = 65; a->report_id = 2;
    CHECK(try_open(NULL) == 0 && feat_id == 2 && feat_len == 65);
    CHECK(hid_set(cmd, TIMEOUT) == 0 && sent_len == 65 && sent_id == 2);
    done();

    /* more value caps than the 8 the fixed array once had */
    a = add(P_2131, VID, 0x2131, NULL);
    a->nvalue = 12;
    CHECK(try_open(NULL) == 0 && opened() == a && feat_id == 1 && feat_len == 9);
    done();
    a = add(P_2131, VID, 0x2131, NULL);
    a->nvalue = 0; a->nbutton = 300;
    CHECK(try_open(NULL) == 0 && opened() == a && feat_id == 1);
    done();

    /* no card: nothing at all, only other devices, only collections that can't hold the 8 bytes */
    CHECK(NONE(try_open(NULL)));
    done();
    add(P_MOUSE, 0x046D, 0xC52B, NULL);
    CHECK(NONE(try_open(NULL)));
    done();
    for (int len = 0; len < 3; len++) {
        a = add(P_2131, VID, 0x2131, NULL);
        a->feat_len = (USHORT)(len == 0 ? 0 : len == 1 ? 8 : 66);
        CHECK(NONE(try_open(NULL)));
        done();
    }

    /* two cards: none without -s, the right one with it, none for a serial nobody has */
    for (int swap = 0; swap < 2; swap++) {
        a = add(P_2131, VID, 0x2131, swap ? L"BBBB" : L"AAAA");
        b = add(P_2130, VID, 0x2130, swap ? L"AAAA" : L"BBBB");
        b->report_id = 0;
        CHECK(SEVERAL(try_open(NULL)));
        done();
        ndevs = 2;
        CHECK(try_open("AAAA") == 0 && opened() == (swap ? b : a) && rw_opens == 1);
        CHECK(feat_id == (swap ? 0 : 1) && card.board->pid == (swap ? 0x2130 : 0x2131));
        done();
        ndevs = 2;
        CHECK(NONE(try_open("CCCC")));
        done();
        ndevs = 2;
        devs[0].serial = devs[1].serial = L"AAAA";      /* as stock cards are */
        CHECK(SEVERAL(try_open("AAAA")));
        done();
        /* ... and when one of the two does not give its serial number, the other is not "the
         * one with that number": nothing is opened. Without -s nothing depends on the number. */
        for (int q = 0; q < 2; q++) {
            ndevs = 2;
            devs[q].no_serial = 1;
            CHECK(UNSURE(try_open("AAAA")) && SAID("no serial number"));
            done();
            ndevs = 2;
            CHECK(SEVERAL(try_open(NULL)));
            done();
            devs[q].no_serial = 0;
        }
        /* the same with different numbers: the silent one could be the one that was asked for */
        ndevs = 2;
        devs[0].serial = L"AAAA"; devs[1].serial = L"BBBB";
        devs[1].no_serial = 1;
        CHECK(UNSURE(try_open("AAAA")));
        done();
        /* a foreign device that gives no serial number is not asked */
        ndevs = 1;
        devs[0].no_serial = 0;
        {
            struct sim_dev *f = add(L"\\\\?\\hid#vid_046d&pid_c52b#7&1&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}", 0x046D, 0xC52B, NULL);
            f->no_serial = 1;
            CHECK(try_open("AAAA") == 0 && rw_opens == 1);
            done();
        }
    }

    /*
     * The case of the review: two cards, and Windows has no report details for one. It was
     * left out of the count, and the other was opened for writing without -s. Each query
     * that can fail, the silent card first and last, without and with -s for the good card.
     */
    for (int q = 0; q < 5; q++) for (int last = 0; last < 2; last++) for (int s = 0; s < 2; s++) {
        struct sim_dev *bad;
        if (last) add(P_2130, VID, 0x2130, L"GOOD");
        bad = add(P_2131, VID, 0x2131, L"BAD");
        if (!last) add(P_2130, VID, 0x2130, L"GOOD");
        if (q == 0) bad->no_pp = 1;
        if (q == 1) bad->no_caps = 1;
        if (q == 2) bad->list_status = HIDP_STATUS_INVALID_PREPARSED_DATA;
        if (q == 3) bad->list_status = HIDP_STATUS_BUFFER_TOO_SMALL;
        if (q == 4) { bad->nvalue = 0; bad->nbutton = 2; bad->list_status = HIDP_STATUS_BUFFER_TOO_SMALL; }
        int r = try_open(s ? "GOOD" : NULL);
        if (!UNSURE(r)) fprintf(report, "  query %d, silent card %s, %s: r=%d, %d opened for writing, said: %s",
                                q, last ? "last" : "first", s ? "-s GOOD" : "no -s", r, rw_opens, said);
        CHECK(UNSURE(r));
        done();
    }

    /* a card that does not even give its IDs, known by its path alone, next to a good one */
    for (int q = 0; q < 2; q++) for (int last = 0; last < 2; last++) for (int upper = 0; upper < 2; upper++) {
        struct sim_dev *bad;
        if (last) add(P_2131, VID, 0x2131, L"GOOD");
        bad = add(upper ? P_2130B : P_2130, VID, 0x2130, L"BAD");
        if (!last) add(P_2131, VID, 0x2131, L"GOOD");
        if (q) bad->no_attr = 1; else bad->no_create = 1;
        CHECK(UNSURE(try_open(NULL)));
        CHECK(UNSURE(try_open("GOOD")));
        done();
    }
    a = add(P_ROM, 0x534D, 0x2130, NULL);       /* a silent ROM loader too, and on its own */
    a->no_attr = 1;
    CHECK(UNSURE(try_open(NULL)));
    add(P_2131, VID, 0x2131, NULL);
    CHECK(UNSURE(try_open(NULL)));
    done();

    /* other devices must not be in the way, whatever they refuse */
    for (int q = 0; q < 5; q++) for (int last = 0; last < 2; last++) {
        if (last) a = add(P_2131, VID, 0x2131, NULL);
        b = add(q == 4 ? P_SHORT : P_MOUSE, 0x046D, 0xC52B, NULL);
        if (!last) a = add(P_2131, VID, 0x2131, NULL);
        if (q == 0) b->no_create = 1;
        if (q == 1 || q == 4) b->no_attr = 1;   /* 4: a path that ends inside the ID */
        if (q == 2) b->no_pp = 1;
        if (q == 3) b->no_caps = 1;
        CHECK(try_open(NULL) == 0 && opened() == a && rw_opens == 1);
        done();
    }

    /* a second top-level collection without the feature report: one card, not two, not none */
    for (int last = 0; last < 2; last++) for (int len = 0; len < 2; len++) {
        if (last) a = add(P_2131, VID, 0x2131, NULL);
        b = add(P_COL2, VID, 0x2131, NULL);
        if (!last) a = add(P_2131, VID, 0x2131, NULL);
        b->feat_len = len ? 5 : 0;
        b->nvalue = len ? 1 : 0;
        CHECK(try_open(NULL) == 0 && opened() == a && rw_opens == 1 && feat_len == 9);
        done();
    }
    /* but one whose details are missing could be the one with the report */
    a = add(P_2131, VID, 0x2131, NULL);
    b = add(P_COL2, VID, 0x2131, NULL);
    b->no_pp = 1;
    CHECK(UNSURE(try_open(NULL)));
    done();

    /* a listing that breaks opens nothing, even after it found the card */
    add(P_2131, VID, 0x2131, NULL);
    enum_fails_at = 1;
    CHECK(try_open(NULL) == -1 && !rw_opens && SAID("Cannot list HID devices"));
    done();

    /* the interface or the lock in use elsewhere */
    a = add(P_2131, VID, 0x2131, NULL);
    a->busy = 1;
    CHECK(try_open(NULL) == -1 && rw_opens == 1 && SAID("another program has the card's HID interface open"));
    done();
    add(P_2131, VID, 0x2131, NULL);
    mutex_taken = 1;
    CHECK(try_open(NULL) == -1 && SAID("another open-ms2130 program is using the card"));
    done();

    if (!freopen("/dev/null", "w", stderr)) return 1;
    remove(tmp);
    if (!failed) fputs("flash tool, Windows card selection: all tests passed\n", report);
    return failed;
}
