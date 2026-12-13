#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Shrink SDCC's output: replace each inline copy of a src/xmem.c helper body (32/16-bit
XDATA loads and stores, 32-bit register moves) with `lcall` to it (3 bytes instead of 4-11).

Runs on the .asm SDCC wrote, after all of SDCC's own optimization (Makefile), so nothing
re-optimizes around the call (SDCC's peephole liveness assumes a call reads no r0-r7 and
would drop the register moves feeding a store helper). A match is a run of consecutive
instruction lines, equal to the helper body ignoring whitespace: the same instructions run
in the same order, and leave A, r0-r7, DPTR and the flags the same. The only difference is
the 2-byte return address on the stack (counted by tools/stack_depth.py).

Each call costs an lcall + ret, so functions on the main loop's steady-state path while
streaming keep SDCC's inline code (--keep, from XMEM_KEEP in the Makefile): the 2560x1440
genlock treats an event seen after a main-loop pass longer than gl_dbg_late (250 us) as
late, and with every function shortened, 2-4x as many events were late and the output
tore 3 frames in a row about once per 2,000 frames.

    tools/xmem_subst.py file.asm [--keep func,func...] [--xmem src/xmem.c]
"""
import re
import sys


def norm(s):
    return re.sub(r'\s*,\s*', ',', re.sub(r'\s+', ' ', s.split(';')[0].strip()))


def helpers(path):
    out, name, body = [], None, None
    for line in open(path):
        m = re.match(r'^void (xd_\w+)\(void\) __naked \{', line)
        if m:
            name, body = m.group(1), None
        elif name and '__asm' in line and '__endasm' not in line:
            body = []
        elif name and body is not None and '__endasm' in line:
            if body[-1] != 'ret':
                sys.exit(f'{path}: {name} must end with ret')
            out.append((name, body[:-1]))
            name, body = None, None
        elif body is not None and norm(line):
            body.append(norm(line))
    return sorted(out, key=lambda h: -len(h[1]))


def main():
    args = sys.argv[1:]
    opt = lambda k, d: args[args.index(k) + 1] if k in args else d
    asm = args[0]
    hs = helpers(opt('--xmem', 'src/xmem.c'))
    keep = {'_' + f for f in opt('--keep', '').replace(',', ' ').split()}
    lines = open(asm).read().split('\n')
    if any(re.match(r'^_xd_\w+:', l) for l in lines):
        return                                   # xmem.c itself
    out, i, func = [], 0, None
    code = lambda l: norm(l) and not norm(l).startswith('.') and not norm(l).endswith(':')
    while i < len(lines):
        m = re.match(r'^(_\w+):', lines[i])
        if m and '_sloc' not in m.group(1):
            func = m.group(1)
        for name, body in ([] if func in keep else hs):
            k = len(body)
            win = lines[i:i + k]
            if len(win) == k and all(code(l) for l in win) and [norm(l) for l in win] == body:
                out.append('\tlcall\t_' + name + '\t; tools/xmem_subst.py')
                i += k
                break
        else:
            out.append(lines[i])
            i += 1
    # Self-check: expanding the calls again must give back SDCC's instruction stream
    body = dict(hs)
    exp = []
    for l in out:
        m = re.match(r'^\tlcall\t_(xd_\w+)\t; tools/xmem_subst.py$', l)
        exp += body[m.group(1)] if m else ([norm(l)] if norm(l) else [])
    if exp != [norm(l) for l in lines if norm(l)]:
        sys.exit(asm + ': substitution self-check failed')
    open(asm, 'w').write('\n'.join(out))


if __name__ == '__main__':
    main()
