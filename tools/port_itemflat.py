#!/usr/bin/env python3
"""Finds the game addresses TechKi 平躺掉落物 (itemflat/ItemFlatMod.cpp) needs in a libminecraftpe.so build.

Usage: tools/port_itemflat.py path/to/libminecraftpe.so [--render 0xVA] [--write <game version>]

Needs pyelftools, capstone and numpy (same as tools/port_bot.py, whose Lib it uses). Everything is read
from ItemRenderer::render: found from the RTTI name ItemRenderer (vtable slot 3), or on builds without
RTTI class names (1.26.71) from its shape (`if (!skip) t = (age + a) * 0.05f`). Prints the checks it made
and the version's file, versions/<version>/ItemFlat.h (--write 1.26.80 puts it there; the fields are in
itemflat/ItemFlatData.h); read the checks, and test in game.

What render looks like (all known builds):
  actor = *data; ... distance to the camera (reads the actor's position pointer)
  if (!actor.skip) { t = (age + a) * 0.05; y += sin(2t + bob) * 0.1 + 0.1 (inline, or in a helper
  render calls with the actor); glm::rotate(m, t * k, {0, 1, 0}) }
  shape = block ? graphics(block)->shape : item->vt[slot](); if (is3D(shape) || stack.hasTag(tag)) ...
"""
import re
import struct
import sys

import numpy as np

sys.path.insert(0, __file__.rsplit('/', 1)[0])
from port_bot import Lib, imm, put_file, take_version  # noqa: E402

FMOV_M1 = 0x1E3E1000  # fmov s0, #-1.0 (| register)


def fail(what):
    sys.exit(f'FAILED: {what}')


def reg(op, k=0):
    return op.split(',')[k].strip().lstrip('[').rstrip(']!')


class Port:
    def __init__(self, lib):
        self.L = lib
        self.notes = []

    def flen(self, fn):
        L = self.L
        L.func_start(fn)
        st = L._starts
        i = int(np.searchsorted(st, fn, side='right'))
        return int(st[i] - fn) // 4 if i < len(st) else 0

    def body(self, fn, cap=4000):
        return self.L.dis(fn, min(self.flen(fn) or cap, cap))

    def tiny(self, fn):
        """`ldr x0|w0, [x0, #off]; ret` -> ('ldr', off); `add x0, x0, #off; ret` -> ('add', off); else None."""
        a, b = self.L.dis(fn, 2)
        if b.mnemonic != 'ret' or not a.op_str.startswith(('x0, [x0, #', 'w0, [x0, #', 'x0, x0, #')):
            return None
        return a.mnemonic, imm(a.op_str)

    def build_id(self):
        L = self.L
        for seg in L.elf.iter_segments():
            if seg['p_type'] != 'PT_NOTE':
                continue
            p, end = seg['p_offset'], seg['p_offset'] + seg['p_filesz']
            while p + 12 <= end:
                namesz, descsz, ntype = struct.unpack_from('<III', L.data, p)
                size = 12 + (namesz + 3) // 4 * 4 + (descsz + 3) // 4 * 4
                if ntype == 3 and L.data[p + 12:p + 16] == b'GNU\0' and descsz == 20:
                    return seg['p_vaddr'] + p - seg['p_offset'], L.data[p + 16:p + 36].hex()
                p += size
        fail('no build-id note')

    # ---- render ----
    def bob_starts(self):
        """Functions with `ldrb w, [xA, #skip]; tb(n)z|cb(n)z ...; ldr w|s, [xA, #age] ... movk #0x3d4c, lsl #16` (0.05f)."""
        L = self.L
        out = {}
        for pc in L.find_words(0xFFFFFFE0, 0x72A7A980):  # movk wN, #0x3d4c, lsl #16
            ins = L.dis(int(pc) - 4 * 20, 21)
            for j in range(len(ins) - 1, len(ins) - 8, -1):
                z = ins[j]
                if not (z.mnemonic == 'ldr' and z.op_str[0] in 'ws' and ', #0x' in z.op_str):
                    continue
                a = reg(z.op_str, 1)
                for k in range(j - 1, 0, -1):
                    x, y = ins[k - 1], ins[k]
                    if x.mnemonic == 'ldrb' and reg(x.op_str, 1) == a and ', #0x' in x.op_str and \
                            y.mnemonic in ('tbnz', 'cbnz', 'tbz', 'cbz') and reg(y.op_str) == reg(x.op_str):
                        out[L.func_start(int(pc))] = (a, imm(x.op_str), imm(z.op_str), int(pc))
                        break
                break
        return out

    def run(self, render=None):
        L, r = self.L, {}
        r['note_va'], r['build_id'] = self.build_id()
        print('build-id', r['build_id'], 'note at', hex(r['note_va']))

        shapes = self.bob_starts()
        if render is None:
            vts = L.vtables('ItemRenderer') or self.tail_vtables(b'12ItemRenderer')
            if vts:
                render = L.slot(vts[0], 3)
                print('ItemRenderer vtable', hex(vts[0]), '-> render (slot 3)', hex(render))
                if render not in shapes:
                    self.notes.append('check: render from RTTI does not have the bob shape')
            else:
                cands = [f for f in shapes if any(x.mnemonic == 'ldr' and x.op_str.endswith(', [x2]')
                                                  for x in L.dis(f, 24)) or self.getter_of_x2(f)]
                if len(cands) != 1:
                    fail(f'no RTTI name ItemRenderer; render by shape: {[hex(c) for c in cands]} (pass --render)')
                render = cands[0]
                print('render (no RTTI; by its shape)', hex(render))
                self.notes.append('check: render found by its shape (no RTTI name), not from the vtable')
        r['render'] = render
        ins = self.body(render)
        if render not in shapes:
            fail('render has no `if (!skip) t = (age + a) * 0.05f`')
        A, r['skip'], age, bob_pc = shapes[render]
        print('actor in %s; skip flag +%#x, age +%#x' % (A, r['skip'], age))
        first = L.dis(render, 30)
        if not (any(x.mnemonic == 'ldr' and x.op_str == f'{A}, [x2]' for x in first) or self.getter_of_x2(render)):
            self.notes.append('check: render does not take the actor as *data (x2) the way ItemFlatMod.cpp reads it')
        pcs = [x.address for x in ins]
        at = {x.address: k for k, x in enumerate(ins)}

        # ItemStack in the actor, and stack -> block / item
        stack_adds = [k for k, x in enumerate(ins) if x.mnemonic == 'add' and x.op_str.startswith('x0, %s, #' % A)
                      and 0x200 <= imm(x.op_str) < 0x600]
        if not stack_adds:
            fail('ItemStack offset')
        r['stack'] = imm(ins[stack_adds[0]].op_str)
        print('ItemStack at +%#x' % r['stack'])
        r['stack_item'] = r['stack_block'] = 0
        # stack -> item: `add x0, A, #stack; bl I` whose result is null-checked (orr with the block, or cbz);
        # stack -> block: the `add x0, A, #stack; bl B` just before it
        calls = [k + 1 for k in stack_adds if ins[k + 1].mnemonic == 'bl']
        ki = next((k for k in calls[1:] if ins[k + 1].mnemonic == 'cbz' and ins[k + 1].op_str.startswith('x0,') or
                   ins[k + 1].mnemonic == 'orr' and ins[k + 1].op_str.endswith(', x0')), None)
        if ki is not None and ki < 80:
            r['stack_item'] = imm(ins[ki].op_str)
            kb = max(k for k in calls if k < ki)
            fb = imm(ins[kb].op_str)
            nxt = ins[kb + 1]
            if nxt.mnemonic in ('mov', 'cbnz') and reg(nxt.op_str, 1 if nxt.mnemonic == 'mov' else 0) == 'x0':
                r['stack_block'] = fb  # returns BlockLegacy*
            elif nxt.mnemonic == 'ldr' and nxt.op_str.endswith(', [x0]'):  # returns WeakPtr<BlockLegacy> const&
                b = ' '.join(x.op_str for x in L.dis(fb, 7))
                if '[x0, #8]' not in b or '#0x38]' not in b:
                    self.notes.append('check: stack -> block (%#x) is not `item(+8)->vt[0x38]`' % fb)
            else:
                fail('stack -> block result use')
        else:  # 1.21.130: both inline (WeakPtr<Item> at stack + 8, its vtable +0x38)
            if not any(x.mnemonic == 'ldr' and x.op_str.endswith('[%s, #%#x]' % (A, r['stack'] + 8)) for x in ins):
                self.notes.append('check: item / block of the stack are inline but stack + 8 is never read')
            if not any(x.mnemonic == 'ldr' and x.op_str.endswith('#0x38]') for x in ins[:80]):
                self.notes.append('check: no Item vtable +0x38 call (getLegacyBlock) near the start')
        print('stack -> block %#x, stack -> item %#x (0: inline)' % (r['stack_block'], r['stack_item']))

        # position pointer: the distance check reads it (inline, or through `ldr x0, [x0, #pos]; ret`)
        r['pos'] = None
        for k, x in enumerate(ins[:200]):
            if x.mnemonic == 'ldr' and x.op_str.startswith('x') and reg(x.op_str, 1) == A and '#' in x.op_str:
                d = reg(x.op_str)
                if any(y.mnemonic in ('ldr', 'ldur', 'ldp') and '[%s' % d in y.op_str and y.op_str.split(',')[0][0] in 'sdq'
                       for y in ins[k + 1:k + 7]):
                    r['pos'] = imm(x.op_str)
                    break
            if x.mnemonic == 'bl' and ins[k - 1].op_str == 'x0, %s' % A and ins[k - 1].mnemonic == 'mov':
                t = self.tiny(imm(x.op_str))
                if t and t[0] == 'ldr' and any(y.mnemonic == 'ldp' and y.op_str.endswith('[x0]') for y in ins[k + 1:k + 7]):
                    r['pos'] = t[1]
                    break
        if r['pos'] is None:
            fail('position pointer (take it from tools/port_bot.py "Actor: position at")')
        print('position pointer at +%#x' % r['pos'])

        # bob: two sin(2t + bob) calls (bl sinf, or a sin-table load) in render or in a helper it calls
        kb = at[bob_pc]
        sins = self.sin_sites(ins, A)
        where = render
        if not sins:
            helper = None
            for k in range(kb, kb + 12):
                if ins[k].mnemonic == 'bl' and any(y.op_str == 'x0, %s' % A for y in ins[k - 10:k]):
                    helper = imm(ins[k].op_str)
                    break
            if helper is None:
                fail('bob helper')
            hins = self.body(helper)
            hr = next((reg(x.op_str) for x in hins[:14] if x.mnemonic == 'mov' and x.op_str.endswith(', x0')), None)
            sins = self.sin_sites(hins, hr)
            where = helper
            callers = L.callers(helper)
            print('bob helper %#x (actor in %s), called from %s' % (helper, hr, [hex(c) for c in callers]))
            if len(callers) != 1:
                self.notes.append('check: the bob helper has %d callers; the sin patch changes them all' % len(callers))
        if len(sins) != 2:
            fail(f'sin sites in {where:#x}: {sins}')
        r['bob'] = sins[0][2]
        r['sin'] = [s[0] for s in sins]
        r['sin_insn'] = [struct.unpack_from('<I', L.data, L.off(s[0]))[0] for s in sins]
        r['sin_patch'] = [s[1] for s in sins]
        print('bob offset +%#x; sin at %s' % (r['bob'], ', '.join('%#x (%08x -> %08x)' % (a, b, c) for a, b, c in
                                                               zip(r['sin'], r['sin_insn'], r['sin_patch']))))

        # glm::rotate(m, angle, axis): the first call after the bob with x1 = &axis on the stack, x8 = result
        r['rotate'] = None
        for k in range(kb, len(ins)):
            x = ins[k]
            if x.mnemonic == 'bl':
                pre = ins[k - 4:k]
                a1 = next((y for y in pre if y.mnemonic == 'add' and y.op_str.startswith('x1, sp, #')), None)
                if a1 and any(y.mnemonic == 'add' and y.op_str.startswith('x8, sp, #') for y in pre):
                    r['rotate'] = imm(x.op_str)
                    axis = self.axis(ins[max(0, k - 30):k], imm(a1.op_str))
                    if axis != (0.0, 1.0):
                        self.notes.append('check: rotate axis x/y read as %s, want (0, 1)' % (axis,))
                    break
        if r['rotate'] is None:
            fail('glm::rotate call')
        print('glm::rotate %#x' % r['rotate'])

        # 3D or flat: block graphics / item shape, is3D(shape), stack.hasTag(tag)
        kt = None
        for k, x in enumerate(ins):
            if x.mnemonic == 'bl' and ins[k - 1].op_str == 'w2, wzr' and \
                    ins[k - 2].op_str == 'x0, %s, #%#x' % (A, r['stack']) and ins[k - 3].op_str.startswith('x1, x1, #'):
                kt = k
                break
        if kt is None:
            fail('stack.hasTag call')
        r['has_tag'] = imm(ins[kt].op_str)
        r['tag'] = imm(ins[kt - 4].op_str) + imm(ins[kt - 3].op_str)
        k3 = next(k for k in range(kt - 1, kt - 12, -1) if ins[k].mnemonic == 'bl')
        if not ins[k3 - 1].op_str.startswith('w0, w'):
            fail('is3D(shape) call')
        r['is3d'] = imm(ins[k3].op_str)
        S = reg(ins[k3 - 1].op_str, 1)  # the shape register
        # item shape: `ldr x8, [x8, #slot] ... blr x8; mov S, w0`; 1.26.71 has none (no block: shape -1)
        r['item_slot'] = 0
        for k in range(k3 - 1, 0, -1):
            if ins[k].mnemonic == 'blr' and ins[k + 1].op_str == '%s, w0' % S:
                r['item_slot'] = next(imm(ins[j].op_str) for j in range(k - 1, k - 4, -1)
                                      if ins[j].op_str.startswith('x8, [x8, #'))
                break
        if not r['item_slot']:
            if not any(x.mnemonic == 'mov' and x.op_str == '%s, #-1' % S for x in ins[:k3]):
                fail('item shape virtual call')
            self.notes.append('check: render has no item shape call; a stack without a block counts as shape -1')
        # block graphics: `bl G; cbz x0` then the shape at +off (`bl ldr-w0-getter` or `ldr wN, [x0, #off]`)
        kg = None
        for k in range(k3 - 1, 1, -1):
            x, c, s = ins[k], ins[k + 1], ins[k + 2]
            if x.mnemonic == 'bl' and c.mnemonic == 'cbz' and c.op_str.startswith('x0,'):
                if s.mnemonic == 'bl' and (self.tiny(imm(s.op_str)) or ('',))[0] == 'ldr':
                    r['shape_off'] = self.tiny(imm(s.op_str))[1]
                elif s.mnemonic == 'ldr' and s.op_str.startswith('w') and ', [x0, #' in s.op_str:
                    r['shape_off'] = imm(s.op_str)
                else:
                    continue
                kg = k
                break
        if kg is None:
            fail('block graphics call')
        r['graphics'] = imm(ins[kg].op_str)
        a = ins[kg - 1]
        r['graphics_arg'] = imm(a.op_str) if a.mnemonic == 'ldr' and a.op_str.startswith('x0, [') else 0
        print('block graphics %#x (arg: block%s), shape at +%#x; item shape vt +%#x; is3D %#x; hasTag %#x tag %#x' % (
            r['graphics'], ' +%#x' % r['graphics_arg'] if r['graphics_arg'] else '', r['shape_off'], r['item_slot'],
            r['is3d'], r['has_tag'], r['tag']))
        return r

    def tail_vtables(self, name):
        """Vtables named by `name` when it is the tail of a longer string (1.26.45): any exact "name\\0"."""
        L = self.L
        out = []
        for m in re.finditer(re.escape(name + b'\0'), L.data):
            sa = L.va_of_off(m.start())
            for slot in L.byaddend.get(sa, []) if sa else []:
                out += [s + 8 for s in L.byaddend.get(slot - 8, []) if (s - 8) not in L.rel]
        return sorted(set(out))

    def getter_of_x2(self, fn):
        """`mov x0, x2; bl G` with G = `ldr x0, [x0]; ret` near the start (1.26.45/52)."""
        ins = self.L.dis(fn, 24)
        for k, x in enumerate(ins[:-1]):
            if x.mnemonic == 'mov' and x.op_str == 'x0, x2':
                for y in ins[k + 1:k + 8]:
                    if y.mnemonic == 'bl':
                        a, b = self.L.dis(imm(y.op_str), 2)
                        return a.op_str == 'x0, [x0]' and b.mnemonic == 'ret'
        return False

    def sin_sites(self, ins, A):
        """[(pc, patch, bob)]: `ldr sN, [A, #bob] ... bl sinf` twice, or `ldr sN, [A, #bob] ... ldr sM, [xT, wI, uxtw #2]`."""
        calls, table = [], []
        for k, x in enumerate(ins):
            if not (x.mnemonic == 'ldr' and x.op_str.startswith('s') and reg(x.op_str, 1) == A and '#' in x.op_str):
                continue
            off = imm(x.op_str)
            for y in ins[k + 1:k + 6]:
                if y.mnemonic == 'bl':
                    calls.append((y.address, FMOV_M1, off, imm(y.op_str)))
                    break
            for y in ins[k + 1:k + 16]:
                if y.mnemonic == 'ldr' and re.fullmatch(r's\d+, \[x\d+, w\d+, uxtw #2\]', y.op_str):
                    table.append((y.address, FMOV_M1 | int(reg(y.op_str)[1:]), off, None))
                    break
        for group in (calls, table):
            by = {}
            for c in group:
                by.setdefault((c[2], c[3]), []).append(c)
            two = [v for v in by.values() if len(v) == 2]
            if len(two) == 1:
                return [c[:3] for c in two[0]]
        if table:  # 1.21.130: the first table load's bob read sits a few instructions further up
            loads = [y for y in ins if y.mnemonic == 'ldr' and re.fullmatch(r's\d+, \[x\d+, w\d+, uxtw #2\]', y.op_str)]
            offs = {c[2] for c in table}
            if len(loads) == 2 and len(offs) == 1:
                return [(y.address, FMOV_M1 | int(reg(y.op_str)[1:]), offs.pop()) for y in loads]
        return []

    def axis(self, ins, sp_off):
        """(x, y) of the vec3 at [sp, #sp_off]: stored from a d register loaded from a constant."""
        L = self.L
        for k in range(len(ins) - 1, -1, -1):
            x = ins[k]
            if x.mnemonic == 'str' and x.op_str.startswith('d') and x.op_str.endswith('[sp, #%#x]' % sp_off):
                d = reg(x.op_str)
                for j in range(k - 1, -1, -1):
                    y = ins[j]
                    if y.mnemonic == 'ldr' and reg(y.op_str) == d:
                        base = reg(y.op_str, 1)
                        page = next(imm(z.op_str) for z in ins[j::-1] if z.mnemonic == 'adrp' and reg(z.op_str) == base)
                        return struct.unpack_from('<ff', L.data, L.off(page + imm(y.op_str)))
        return None


def main():
    args = sys.argv[1:]
    version, write = take_version(args)
    render = None
    if '--render' in args:
        i = args.index('--render')
        render = int(args[i + 1], 16)
        del args[i:i + 2]
    p = Port(Lib(args[0]))
    r = p.run(render)

    def patch(w):
        return {FMOV_M1: 'kFmovS0', FMOV_M1 | 1: 'kFmovS1'}.get(w, '%#x' % w)

    put_file(version, 'ItemFlat.h', [
        '#pragma once',
        f'// TechKi 平躺掉落物在 {version} 里用到的地址（文件 VA）：tools/port_itemflat.py 打印的。每一项是什么见 '
        'itemflat/ItemFlatData.h。',
        '', '#include "itemflat/ItemFlatData.h"', '', 'namespace techki::itemflat {', '',
        f'inline constexpr Build kBuild_{version.replace(".", "_")} = {{',
        f'    "{version}",',
        '    "%s",' % r['build_id'],
        '    %#x,' % r['note_va'],
        '    %#x, %#x, {%#x, %#x}, %#x, %#x, {%s, %s}, %#x, %#x,' % (
            r['render'], r['rotate'], r['sin'][0], r['sin'][1], r['sin_insn'][0], r['sin_insn'][1],
            patch(r['sin_patch'][0]), patch(r['sin_patch'][1]), r['skip'], r['bob']),
        '    ' + ' '.join(('%#x' % v if v else '0') + ',' for v in (
            r['pos'], r['stack'], r['stack_block'], r['stack_item'], r['graphics'], r['graphics_arg'], r['shape_off'],
            r['item_slot'], r['is3d'], r['has_tag'], r['tag'])),
        '};', '', '}  // namespace techki::itemflat'], write)
    for n in p.notes:
        print(n)


if __name__ == '__main__':
    main()
