# Instructions for coding agents

open-ms2130 is firmware for an 8051 (MS2130, MS2131, MS2130S), written in C for SDCC, with host tools in `tools/` and simulations in `tests/`.

**Before the first edit, read [Coding Guidelines](docs/DEVELOPMENT.md#coding-guidelines) in `docs/DEVELOPMENT.md`, including the two sections after it (Code Size, Writing Small and Fast 8051 C).** They are binding. This file only points to them. When the two differ, `docs/DEVELOPMENT.md` is right.

The rules that are missed most easily:

- Search for an existing helper before you write one. Never add a second version of something.
- No recursion, function pointers, floating point or struct assignment in the firmware. Never block the main loop, and give every wait a limit.
- Measure the size of the finished image for every change that is meant to save space.
- Build all three boards, with SDCC 4.6.0 and 4.2.0, and run the whole [checklist](docs/DEVELOPMENT.md#checklist-for-a-change) before you call a change done.
- Never flash a device unless the user asks for it, and read [Safe Flashing Rules](docs/DEVELOPMENT.md#safe-flashing-rules) first.
- Say what you did not test, above all on which boards.

Registers and the HID protocol: `docs/registers.md`. MS2130S: `docs/MS2130S.md`. File list: `README.md`.
