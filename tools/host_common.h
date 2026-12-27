/* SPDX-License-Identifier: MIT */
#ifndef HOST_COMMON_H
#define HOST_COMMON_H

/*
 * What open-ms2130-ctl and open-ms2130-flash share. Both are one source file, so these are static functions,
 * to be included after the system headers.
 */
#ifdef _WIN32

#ifndef IOCTL_HID_GET_FEATURE /* hidclass.h, not always installed with the user-mode headers */
#define IOCTL_HID_GET_FEATURE CTL_CODE(FILE_DEVICE_KEYBOARD, 100, METHOD_OUT_DIRECT, FILE_ANY_ACCESS)
#define IOCTL_HID_SET_FEATURE CTL_CODE(FILE_DEVICE_KEYBOARD, 100, METHOD_IN_DIRECT, FILE_ANY_ACCESS)
#endif

static int last_error(void) {
    DWORD e = GetLastError();
    return -(int)(e ? e : ERROR_GEN_FAILURE);
}

/* One lock per HID interface in this Windows session, which llmon takes too: the name must not change. Hash the
   path so names stay short even when the serial is unavailable. See docs/DEVELOPMENT.md. */
static HANDLE open_mutex(const wchar_t *path) {
    uint64_t hash = UINT64_C(14695981039346656037);
    char name[64];
    for (; *path; ++path) {
        wchar_t c = *path;
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        hash = (hash ^ c) * UINT64_C(1099511628211);
    }
    snprintf(name, sizeof(name), "Local\\open-ms2130-hid-%016llx", (unsigned long long)hash);
    return CreateMutexA(NULL, FALSE, name);
}

static void utf8_of(const wchar_t *w, char *out, int n) {
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, n, NULL, NULL)) out[0] = 0;
}

#elif !defined(FLASH_SIM_HIDCLASS)   /* libusb */

/*
 * Linux: keep the USB controller of a card's bus awake until this program ends. With nothing else on it, a
 * controller powers down the moment a restarting card leaves, and some then miss its return: the card
 * runs, but the PC does not list it until a replug (seen on a laptop's USB-C port, about 1 restart in
 * 10; never behind a hub). An open file on the bus's root hub is enough to keep it awake, and reading
 * it needs no rights. Without it the restart works as before.
 */
static void keep_bus_awake(unsigned bus) {
#ifdef __linux__
    static int fd = -1;
    char path[32];
    if (fd >= 0) return;
    snprintf(path, sizeof(path), "/dev/bus/usb/%03u/001", bus);
    fd = open(path, O_RDONLY | O_CLOEXEC);
#else
    (void)bus;
#endif
}

#endif

#endif /* HOST_COMMON_H */
