# SPDX-License-Identifier: MIT
"""tools/short_calls.py: acall and ajmp only where they reach, shared runs near their callers, and nothing else changed."""
from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))
import outline
import short_calls

SIZES = {'lcall': 3, 'ljmp': 3, 'mov': 2, 'sjmp': 2, 'jz': 2, '.db': 0}


def module(name, code, local=()):
    """One instruction, label or `fill n` (n B of code) per line"""
    m = outline.Module.__new__(outline.Module)
    m.name, m.local = name, set(local)
    m.lines = [['\t.area CSEG    (CODE)', 0]]
    for line in code.strip().splitlines():
        op = line.strip()
        if op.startswith('fill '):
            m.lines += [['\tmov\ta,#0x00', 2]] * (int(op[5:]) // 2) + [['\tnop', 1]] * (int(op[5:]) % 2)
        elif op.endswith(':') or op.startswith('.globl'):
            m.lines.append([op if op.endswith(':') else '\t' + op, 0])
        else:
            m.lines.append(['\t' + op.replace(' ', '\t', 1), SIZES.get(op.split()[0], 1)])
    return m


def shorten(modules, base=0):
    before = [[line for line, _ in m.lines] for m in modules]
    layout = short_calls.Layout([u for m in modules for u in short_calls.units_of(m)], {'CSEG': base})
    layout.solve()
    after = [lines for _, lines in short_calls.write(layout, modules)]
    short_calls.check(before, after)
    return layout, [[outline.op_of(line).replace('\t', ' ') for line in lines if outline.op_of(line)] for lines in after]


class ShortCallsTest(unittest.TestCase):
    def test_reach(self):
        # At 0: the call is at `at`, the target behind it at `to`
        def call(at, to, base=0):
            code = f'_f:\nfill {at}\nlcall _g\nfill {to - at - 4}\nret\n_g:\nret'
            return shorten([module('a', code)], base)[1][0][at // 2 + at % 2 + 2]
        self.assertEqual(call(100, 0x700), 'acall _g')
        self.assertEqual(call(100, 0x7FF), 'acall _g')
        self.assertEqual(call(100, 0x800), 'lcall _g')
        self.assertEqual(call(100, 0x700, 0x180), 'lcall _g')   # the page counts, not the distance
        # The chip takes the page of the next instruction, the linker that of the call: both have to be right
        self.assertEqual(call(0x7FC, 0x7FF + 1), 'lcall _g')
        self.assertEqual(call(0x7FE, 0x900), 'lcall _g')
        self.assertEqual(call(0x7FF, 0x900), 'lcall _g')
        self.assertEqual(call(0x800, 0x900), 'acall _g')

    def test_jumps(self):
        code = ['_f:', 'jz 00101$', 'ljmp 00102$', '00101$:', 'mov dptr,#00103$', 'jmp @a+dptr', '00103$:', 'ljmp 00101$',
                'ljmp 00102$', '00102$:', 'ljmp _g', '_g:', 'lcall __divuint', 'ret']
        _, (out,) = shorten([module('a', '\n'.join(code))])
        # Not in the jump table, whose entries are 3 B, and not a library function: nobody knows where that is
        self.assertEqual(out[1:], [op.replace('ljmp 00102$', 'ajmp 00102$', 1) if i == 2 else op.replace('ljmp _g', 'ajmp _g')
                                   for i, op in enumerate(code)])

    def test_shared_run_moves(self):
        run = '.globl __outline_{0}\n__outline_{0}:\nmov r7,a\nret'
        callers = '_b:\n' + 'lcall __outline_0\n' * 3 + 'fill 300\nret\n_b2:\nret'
        modules = [module('a', '_a:\nfill 3000\nlcall __outline_0\nret\n' + run.format(0)), module('b', callers)]
        layout, out = shorten(modules)
        self.assertNotIn('__outline_0:', out[0])
        at = out[1].index('__outline_0:')
        self.assertEqual(out[1][at - 1:at + 3], ['.globl __outline_0', '__outline_0:', 'mov r7,a', 'ret'])
        self.assertEqual(out[1].count('acall __outline_0'), 3)
        # One that uses a name of its own module can't go to another
        modules = [module('a', '_a:\nfill 3000\nret\n' + run.format(0).replace('mov r7,a', 'mov dptr,#_x'), local=['_x']),
                   module('b', callers)]
        layout, out = shorten(modules)
        self.assertIn('__outline_0:', out[0])
        self.assertNotIn('__outline_0:', out[1])

    def test_not_into_a_function_that_goes_on(self):
        # _f runs on into _g: nothing may come between the two
        modules = [module('a', '_a:\nret\n_f:\nlcall __outline_0\nfill 300\n_g:\nret\n.globl __outline_0\n__outline_0:\nmov r7,a\nret')]
        _, (out,) = shorten(modules)
        self.assertEqual(out[out.index('_g:') - 1], 'mov a,#0x00')

    def test_check(self):
        lines = ['\t.area CSEG    (CODE)', '_f:', '\tlcall\t_g', '\tret']
        short_calls.check([lines], [[line.replace('lcall', 'acall') for line in lines]])
        for wrong in (lines[:-1], [line.replace('_g', '_h') for line in lines], lines + ['_g:', '\tret']):
            with self.assertRaises(ValueError):
                short_calls.check([lines], [wrong])


if __name__ == '__main__':
    unittest.main()
