#!/usr/bin/env python3
"""Finds the game addresses the TechKi 假人 mod needs in a libminecraftpe.so build.

Usage: tools/port_bot.py path/to/libminecraftpe.so [--write <game version>]

Needs pyelftools, capstone and numpy. Prints what it found, how it found it,
and at the end the version's file, versions/<version>/Bot.h (--write 1.26.80
puts it there; the fields are in bot/BotData.h). Every value is
found from structure that survives recompiles (RTTI names, the packet
dispatcher, the script API's method names, constants in the code), never from
a fixed address, so the same script works on other versions. It cannot prove
the results right: read the "check" lines, and test in game.
"""
import collections
import os
import re
import struct
import sys

import numpy as np
from capstone import CS_ARCH_ARM64, CS_MODE_ARM, Cs
from elftools.elf.elffile import ELFFile
from elftools.elf.relocation import RelocationSection

R_AARCH64_RELATIVE = 1027


class Lib:
    def __init__(self, path):
        self.f = open(path, 'rb')
        self.data = self.f.read()
        self.elf = ELFFile(self.f)
        self.segs = [(s['p_vaddr'], s['p_offset'], s['p_filesz']) for s in self.elf.iter_segments()
                     if s['p_type'] == 'PT_LOAD']
        self.rel = {}
        for sec in self.elf.iter_sections():
            if isinstance(sec, RelocationSection):
                for r in sec.iter_relocations():
                    if r['r_info_type'] == R_AARCH64_RELATIVE:
                        self.rel[r['r_offset']] = r['r_addend']
            elif sec['sh_type'] in (19, 'SHT_RELR') or sec.name == '.relr.dyn':
                self._relr(sec)
        self.byaddend = collections.defaultdict(list)
        for slot, a in self.rel.items():
            self.byaddend[a].append(slot)
        text = self.elf.get_section_by_name('.text')
        self.text_va, self.text_off, self.text_size = text['sh_addr'], text['sh_offset'], text['sh_size']
        self.w = np.frombuffer(self.data, dtype='<u4', count=self.text_size // 4, offset=self.text_off)
        self.pcs = self.text_va + np.arange(len(self.w), dtype=np.int64) * 4
        self.md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
        self._bl = None

    def _relr(self, sec):
        words = struct.unpack_from(f'<{sec["sh_size"] // 8}Q', self.data, sec['sh_offset'])
        where = 0
        for e in words:
            if e & 1 == 0:
                self.rel[e] = self.u64(e)
                where = e + 8
            else:
                for i in range(63):
                    if (e >> (i + 1)) & 1:
                        a = where + i * 8
                        self.rel[a] = self.u64(a)
                where += 63 * 8

    def off(self, va):
        for v, o, sz in self.segs:
            if v <= va < v + sz:
                return o + va - v
        raise ValueError(hex(va))

    def va_of_off(self, off):
        for v, o, sz in self.segs:
            if o <= off < o + sz:
                return v + off - o
        return None

    def u64(self, va):
        return struct.unpack_from('<Q', self.data, self.off(va))[0]

    def dis(self, va, n=64):
        o = self.off(va)
        return list(self.md.disasm(self.data[o:o + n * 4], va))[:n]

    def calls(self, va, n=200):
        return [int(i.op_str[1:], 16) for i in self.dis(va, n) if i.mnemonic == 'bl' and i.op_str.startswith('#')]

    # ---- RTTI ----
    def vtables(self, name, raw=False):
        """Address points of the vtables of class `name` (lowest first); raw = already mangled.
        A build without RTTI class names (1.26.71) gives them on the command line: --vt Name=0xA,0xB."""
        key = name if raw else f'{len(name)}{name}'
        if key in VT_OVERRIDE:
            return VT_OVERRIDE[key]
        mangled = key.encode() + b'\0'
        out = []
        for m in re.finditer(re.escape(mangled), self.data):
            if m.start() > 0 and self.data[m.start() - 1] != 0:
                continue
            sa = self.va_of_off(m.start())
            for slot in self.byaddend.get(sa, []):
                ti = slot - 8
                out += [s + 8 for s in self.byaddend.get(ti, [])]
        return sorted(set(out))

    def main_vtable(self, name):
        """The longest vtable of the class (its own one, not an empty construction/secondary vtable)."""
        best, n_best = None, -1
        for ap in self.vtables(name):
            n = 0
            while ap + 8 * n in self.rel:
                n += 1
            if n > n_best:
                best, n_best = ap, n
        return best

    def slot(self, ap, i):
        """Vtable entry i, or None past the end of this vtable (the next one starts with a plain offset-to-top)."""
        for k in range(i + 1):
            if ap + 8 * k not in self.rel:
                return None
        return self.rel[ap + 8 * k]

    # ---- code search ----
    def callers(self, target):
        if self._bl is None:
            w = self.w
            isbl = (w & 0xFC000000) == 0x94000000
            imm = (w & 0x3FFFFFF).astype(np.int64)
            imm = np.where(imm & (1 << 25), imm - (1 << 26), imm)
            self._bl = (np.nonzero(isbl)[0], (self.pcs + imm * 4)[isbl])
        idx, dest = self._bl
        return [int(self.pcs[i]) for i in idx[dest == target]]

    def adrp_add_refs(self, target):
        w = self.w
        isadrp = (w & 0x9F000000) == 0x90000000
        immlo = (w >> 29) & 3
        immhi = (w >> 5) & 0x7FFFF
        imm = (immhi.astype(np.int64) << 2) | immlo
        imm = np.where(imm & (1 << 20), imm - (1 << 21), imm)
        page = (self.pcs & ~0xFFF) + (imm << 12)
        out = []
        for i in np.nonzero(isadrp & (page == (target & ~0xFFF)))[0]:
            r = int(w[i]) & 31
            for k in range(1, 9):
                if i + k >= len(w):
                    break
                x = int(w[i + k])
                if (x & 0xFFC00000) == 0x91000000 and ((x >> 5) & 31) == r and ((x >> 10) & 0xFFF) == target & 0xFFF:
                    out.append(int(self.pcs[i + k]))
                    break
        return out

    def func_start(self, va):
        """Start of the function containing va, from the .eh_frame_hdr search table."""
        if not hasattr(self, '_starts'):
            hdr = self.elf.get_section_by_name('.eh_frame_hdr')
            o, base = hdr['sh_offset'], hdr['sh_addr']
            ver, ptr_enc, cnt_enc, tab_enc = self.data[o:o + 4]
            if (ver, cnt_enc, tab_enc) != (1, 0x03, 0x3B):
                raise ValueError('unexpected .eh_frame_hdr encoding')
            count = struct.unpack_from('<I', self.data, o + 8)[0]
            tab = np.frombuffer(self.data, dtype='<i4', count=count * 2, offset=o + 12)
            self._starts = np.sort(tab[0::2].astype(np.int64) + base)
        i = int(np.searchsorted(self._starts, va, side='right')) - 1
        return int(self._starts[i])

    def find_words(self, mask, value):
        return self.pcs[(self.w & mask) == value]


def thunk_target(lib, fn):
    """`sub x0, x0, #k; b target` -> (k, target)."""
    ins = lib.dis(fn, 2)
    if len(ins) == 2 and ins[0].mnemonic == 'sub' and ins[0].op_str.startswith('x0, x0, #') and ins[1].mnemonic == 'b':
        return int(ins[0].op_str.split('#')[1], 16), int(ins[1].op_str[1:], 16)
    return None


def imm(op):
    return int(op.split('#')[-1].rstrip(']!'), 16)


def vtable_set_by(lib, dtor):
    """The vtable a destructor puts back first (adrp + add)."""
    ins = lib.dis(dtor, 40)
    for k, x in enumerate(ins):
        if x.mnemonic == 'adrp':
            reg = x.op_str.split(',')[0]
            for y in ins[k + 1:k + 6]:
                if y.mnemonic == 'add' and y.op_str.startswith(f'{reg}, {reg}, #'):
                    return imm(x.op_str) + imm(y.op_str)
    return None


def follow_flag(lib, fn, reg, n):
    """Follows a bool argument through the first n instructions of fn: the offsets in an object it is stored to as a
    byte, and the functions it is handed to in w4."""
    regs, kept, handed = {reg}, [], []
    for i in lib.dis(fn, n):
        ops, mn = i.op_str.split(', '), i.mnemonic
        if mn in ('bl', 'blr'):
            if mn == 'bl' and 'w4' in regs:
                handed.append(int(i.op_str[1:], 16))
            regs = {x for x in regs if int(x[1:]) >= 19}  # the others do not live through a call
        elif mn in ('strb', 'sturb'):
            if ops[0] in regs and '[sp' not in i.op_str and '[x29' not in i.op_str:
                kept.append(imm(i.op_str))
        elif mn in ('mov', 'and') and len(ops) >= 2 and ops[1] in regs and (len(ops) == 2 or ops[2] == '#1'):
            regs.add(ops[0])
        elif not mn.startswith(('st', 'cb', 'tb', 'cm', 'ccm', 'fcm', 'tst', 'b.', 'ret')) and mn != 'b':
            for d in ops[:2] if mn.startswith('ldp') else ops[:1]:
                regs.discard('w' + d[1:])
    return kept, handed


def saved_as_local(lib, flag):
    """Is the byte at +flag asked (through a getter, or right there) by code around "~local_player"?"""
    at = lib.va_of_off(lib.data.find(b'~local_player\0'))
    for ref in lib.adrp_add_refs(at):
        lo = lib.func_start(ref)
        for i in lib.dis(min(lo, ref - 0x400), 1200):
            if i.mnemonic == 'ldrb' and i.op_str.endswith(f'#{flag:#x}]'):
                return True
            if i.mnemonic == 'bl' and lib.text_va <= int(i.op_str[1:], 16) < lib.text_va + lib.text_size:
                got = lib.dis(int(i.op_str[1:], 16), 2)
                if len(got) == 2 and got[0].op_str == f'w0, [x0, #{flag:#x}]' and got[1].mnemonic == 'ret':
                    return True
    return False


VT_OVERRIDE = {}


def wrap(items, indent='    ', width=118):
    """The items with commas, as lines no longer than width."""
    lines = ['']
    for it in items:
        if lines[-1] and len(indent) + len(lines[-1]) + len(it) + 2 > width:
            lines.append('')
        lines[-1] += (' ' if lines[-1] else '') + it + ','
    return [indent + x for x in lines]


def take_version(args):
    """--write 1.26.80: the version's name and True; else a placeholder, only printed."""
    if '--write' not in args:
        return '<版本>', False
    i = args.index('--write')
    version = args[i + 1]
    del args[i:i + 2]
    if not re.fullmatch(r'\d+(\.\d+){2,3}', version):
        sys.exit(f'--write takes a game version like 1.26.80, not {version}')
    return version, True


def put_file(version, name, lines, write):
    """Prints versions/<version>/<name>, and writes it when asked to."""
    print(f'\n// ---- versions/{version}/{name} ----')
    print('\n'.join(lines))
    if write:
        folder = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'versions', version)
        os.makedirs(folder, exist_ok=True)
        with open(os.path.join(folder, name), 'w', encoding='utf-8') as f:
            f.write('\n'.join(lines) + '\n')
        print('// written; the version also needs a line in versions/Games.h')


def main():
    args = sys.argv[1:]
    version, write = take_version(args)
    while '--vt' in args:  # --vt 12ServerPlayer=0x13dba9a8[,0x...]: vtables of a build without RTTI names
        i = args.index('--vt')
        k, v = args[i + 1].split('=')
        VT_OVERRIDE[k] = [int(x, 16) for x in v.split(',')]
        del args[i:i + 2]
    lib = Lib(args[0])
    r = {}
    notes = []

    def need(cond, what):
        if not cond:
            sys.exit(f'FAILED: {what}')

    # build-id note
    for seg in lib.elf.iter_segments():
        if seg['p_type'] != 'PT_NOTE':
            continue
        p, end = seg['p_offset'], seg['p_offset'] + seg['p_filesz']
        while p + 12 <= end:
            namesz, descsz, ntype = struct.unpack_from('<III', lib.data, p)
            size = 12 + (namesz + 3) // 4 * 4 + (descsz + 3) // 4 * 4
            if ntype == 3 and lib.data[p + 12:p + 16] == b'GNU\0' and descsz == 20:
                r['note_va'] = seg['p_vaddr'] + p - seg['p_offset']
                r['note'] = lib.data[p:p + 36]
            p += size
    need('note' in r, 'no build-id note')
    print('build-id', r['note'][16:].hex(), 'note at', hex(r['note_va']))

    # NetEventCallback::handle(CommandRequestPacket): offset taken from the packet's dispatcher thunk
    disp = lib.vtables('31PacketHandlerDispatcherInstanceI20CommandRequestPacketLb0EE', raw=True)
    need(disp, 'CommandRequestPacket dispatcher')
    hoff = None
    for i in range(8):
        fn = lib.slot(disp[0], i)
        ins = lib.dis(fn, 5) if fn else []
        if len(ins) == 5 and ins[0].op_str == 'x8, [x2]' and ins[3].op_str.startswith('x3, [x8, #') \
                and ins[4].mnemonic == 'br':
            hoff = imm(ins[3].op_str)
        if hoff:
            break
    need(hoff, 'dispatcher handle offset')
    print('NetEventCallback handle(CommandRequestPacket) at vtable +%#x (slot %d)' % (hoff, hoff // 8))

    snh = lib.vtables('ServerNetworkHandler')
    need(snh, 'ServerNetworkHandler vtables')
    nec_ap = None
    for ap in snh:
        t = lib.slot(ap, hoff // 8) and thunk_target(lib, lib.slot(ap, hoff // 8))
        if t:
            nec_ap, (r['nec_off'], r['handle']) = ap, t
            break
    need(nec_ap, 'SNH handle thunk')
    print('SNH::handle(CommandRequestPacket)', hex(r['handle']), ' NetEventCallback subobject at +%#x' % r['nec_off'])
    t = thunk_target(lib, lib.slot(nec_ap, 5))
    need(t, 'SNH::onTick thunk')
    r['on_tick'] = t[1]
    print('SNH::onTick', hex(r['on_tick']))

    for ins in lib.dis(r['handle'], 24):
        if ins.mnemonic == 'add' and re.match(r'x0, x(\d+), #', ins.op_str) and 'cmd_off' not in r:
            r['cmd_off'] = imm(ins.op_str)
        if ins.mnemonic == 'ldrb' and ins.op_str.startswith('w3, [x2, #'):
            r['sub_off'] = imm(ins.op_str)
    need('cmd_off' in r and 'sub_off' in r, 'packet layout in handler')
    print('packet: command string +%#x, sub client +%#x' % (r['cmd_off'], r['sub_off']))

    # _getServerPlayer: the vtable offset most SNH handlers call with w2 = packet sub client id
    cnt = collections.Counter()
    i = 0
    while True:
        fn = lib.slot(nec_ap, i)
        if fn is None:
            break
        i += 1
        t = thunk_target(lib, fn)
        if not t:
            continue
        ins = lib.dis(t[1], 30)
        for k, x in enumerate(ins):
            if x.mnemonic == 'ldrb' and x.op_str == 'w2, [x2, #%#x]' % r['sub_off']:
                for y in ins[k:k + 3]:
                    if y.mnemonic == 'ldr' and y.op_str.startswith('x8, [x8, #'):
                        cnt[imm(y.op_str)] += 1
    need(cnt, 'getServerPlayer calls')
    gsp_off, n = cnt.most_common(1)[0]
    r['get_server_player'] = lib.slot(snh[0], gsp_off // 8)
    print('SNH::_getServerPlayer at primary vtable +%#x (%d handlers) =' % (gsp_off, n), hex(r['get_server_player']))
    # this (x0) may be copied first (1.26.45/52: mov x21, x0, then an assert block before the load)
    this = {'x0'}
    for ins in lib.dis(r['get_server_player'], 60):
        if ins.mnemonic == 'mov' and ins.op_str.endswith(', x0'):
            this.add(ins.op_str.split(',')[0])
        if ins.mnemonic == 'ldr' and ins.op_str.startswith('x0, [') and ins.op_str[5:].split(',')[0] in this and '#' in ins.op_str:
            r['snh_level'] = imm(ins.op_str)
            break
    need('snh_level' in r, 'SNH level member')
    print('SNH -> Level at +%#x' % r['snh_level'])

    # SimulatedPlayer
    sim = lib.vtables('SimulatedPlayer')
    need(sim, 'SimulatedPlayer vtable')
    r['sim_vt'] = sim[0]
    r['sim_dtor'] = lib.slot(sim[0], 8)
    d0 = lib.slot(sim[0], 9)
    need(r['sim_dtor'] in lib.calls(d0, 12), 'deleting dtor calls slot 8')
    sp = lib.main_vtable('ServerPlayer')
    need(sp, 'ServerPlayer vtable')
    r['player_dtor'] = lib.slot(sp, 8)
    need(r['player_dtor'] in lib.calls(lib.slot(sp, 9), 12), 'ServerPlayer deleting dtor calls slot 8')
    print('ServerPlayer dtor', hex(r['player_dtor']))
    sim_tp = lib.slot(sim[0], 22)
    print('SimulatedPlayer vtable', hex(r['sim_vt']), 'dtor', hex(r['sim_dtor']), 'teleportTo (slot 22)', hex(sim_tp))

    # SimulatedPlayer::create: the function with 1.62f (eye height) and 0xdeadc0de, called by a 7-argument wrapper
    movz = lib.find_words(0xFFFFFFE0, 0x52800000 | (0x5C7D << 5))
    c9 = set()
    for a in movz:
        a = int(a)
        win = [struct.unpack_from('<I', lib.data, lib.off(a + 4 * k))[0] for k in range(1, 6)]
        if any((x & 0xFFFFFFE0) == (0x72A00000 | (0x3FCF << 5)) for x in win):
            s = lib.func_start(a)
            body = lib.dis(s, (a - s) // 4 + 120)
            if any(x.mnemonic == 'movk' and x.op_str.endswith('#0xdead, lsl #16') for x in body):
                c9.add(s)
    c9 = [s for s in c9 if lib.callers(s)]
    if len(c9) == 1 and len(lib.callers(c9[0])) != 1:
        c9 = []  # 1.21.130: that one is something else (called twice from one big function)
    if not c9:
        # from SimulatedPlayer's constructor (the other function storing its vtable) up to the 7-argument create,
        # which keeps x6 first thing (mov x22, x6); the inner create is the one under it
        ctor = [lib.func_start(x) for x in lib.adrp_add_refs(r['sim_vt'])]
        ctor = [c for c in ctor if c != lib.func_start(r['sim_dtor'])]
        chain, fn = [], ctor[0] if len(ctor) == 1 else None
        while fn and len(chain) < 5:
            chain.append(fn)
            if any(x.mnemonic == 'mov' and x.op_str.endswith(', x6') for x in lib.dis(fn, 12)):
                break
            up = lib.callers(fn)
            fn = lib.func_start(up[0]) if len(up) == 1 else None
        need(len(chain) >= 2 and fn == chain[-1], 'create from the SimulatedPlayer constructor')
        c9 = [chain[-2]]
        notes.append('check: create found from the constructor up (no 1.62f / 0xdeadc0de function with one caller)')
    if len(c9) > 1:  # 1.26.21/33: another function has both too; the real one builds a SimulatedPlayer
        # the one among SimulatedPlayer's own functions (next to its destructor)
        c9 = [min(c9, key=lambda s: abs(s - r['sim_dtor']))]
        notes.append('check: create (inner) had more than one candidate; took the one nearest SimulatedPlayer\'s destructor')
    need(len(c9) == 1, f'create (inner) candidates {[hex(x) for x in c9]}')
    create9 = c9[0]
    c6 = lib.callers(create9)
    need(len(c6) == 1, 'single caller of inner create')
    r['create'] = lib.func_start(c6[0])
    print('SimulatedPlayer::create', hex(r['create']), '(inner', hex(create9) + ')')
    ins = lib.dis(create9, 400)
    for k, x in enumerate(ins[:-1]):  # the dimension check: bl getDimensionId; cmp w0, w<wanted dimension>
        if x.mnemonic == 'bl' and ins[k + 1].mnemonic == 'cmp' and re.fullmatch(r'w0, w\d+', ins[k + 1].op_str):
            r['get_dim'] = int(x.op_str[1:], 16)
            break
    if 'get_dim' not in r:  # 1.21.130 / 1.26.21/33 inline it here: take the out-of-line one by its shape,
        # stp x29,x30,[sp,#-0x10]!; mov x29,sp; ldr x9,[x0,#0x10]; mov w10,#0x3816; movk w10,#0xaf99,lsl#16
        # (the DimensionType component's type hash), the one with the most callers
        w = lib.w
        hit = np.nonzero((w[:-4] == 0xA9BF7BFD) & (w[1:-3] == 0x910003FD) & (w[2:-2] == 0xF9400809)
                         & (w[3:-1] == 0x528702CA) & (w[4:] == 0x72B5F32A))[0]
        cands = sorted(((len(lib.callers(int(lib.pcs[i]))), int(lib.pcs[i])) for i in hit), reverse=True)
        need(cands, 'getDimensionId (inlined in create, and no function of its shape)')
        r['get_dim'] = cands[0][1]
        body = lib.dis(r['get_dim'], 64)
        body = body[:[x.mnemonic for x in body].index('ret')]
        ret = [x for x in body if re.fullmatch(r'x0|w0', x.op_str.split(',')[0])][-1]
        r['dim_ref'] = ret.mnemonic == 'add'  # add x0, x8, x9, lsl #2: the address of the id (1.21.130); ldr w0: the id
        notes.append(f'check: getDimensionId is inlined in create; took {hex(r["get_dim"])} by its shape '
                     f'({cands[0][0]} callers, returns {"the address of the id" if r["dim_ref"] else "the id"})')
    print('Actor::getDimensionId', hex(r['get_dim']))

    # Level::getNetEventCallback: what GameTest's spawnSimulatedPlayer calls right before create
    for site in lib.callers(r['create']):
        ins = lib.dis(site - 4 * 80, 81)
        for k, x in enumerate(ins):
            if x.mnemonic == 'ldr' and x.op_str.startswith('x9, [x8, #') and k + 2 < len(ins) \
                    and ins[k + 2].mnemonic == 'blr' and ins[k + 1].op_str.startswith('x8, sp'):
                r['level_get_nec'] = imm(x.op_str)
            if x.mnemonic == 'sub' and x.op_str.startswith('x9, x8, #'):
                r['nec_sub'] = imm(x.op_str)
        if 'level_get_nec' in r:
            break
    need('level_get_nec' in r, 'Level::getNetEventCallback')
    print('Level::getNetEventCallback at vtable +%#x; caller subtracts %#x' % (r['level_get_nec'], r.get('nec_sub', -1)))
    if r.get('nec_sub') != r['nec_off']:
        notes.append('check: GameTest subtracts %#x from the NetEventCallback pointer, the handler thunk %#x'
                     % (r.get('nec_sub', -1), r['nec_off']))

    # script API: method name -> binding lambda -> SimulatedPlayer::simulate*
    lo, hi = sim_tp - 0x10000, sim_tp + 0x10000
    names = {'jump': 'jump', 'attack': 'attack', 'useItemInSlot': 'use_item_in_slot', 'interact': 'interact',
             'stopMoving': 'stop_moving', 'stopBreakingBlock': 'stop_destroying', 'stopInteracting': 'stop_interacting',
             'stopUsingItem': 'stop_using_item', 'dropSelectedItem': 'drop_selected', 'disconnect': 'disconnect',
             'respawn': 'respawn', 'moveRelative': 'local_move', 'lookAtLocation': 'look_at', 'setItem': 'set_item',
             'rotateBody': 'rotate_body'}
    def refs_of(js):
        out = []
        for m in re.finditer(re.escape(b'\0' + js.encode() + b'\0'), lib.data):
            sva = lib.va_of_off(m.start() + 1)
            if sva is not None:
                out += lib.adrp_add_refs(sva)
        return out

    # the SimulatedPlayer binding is registered in one place: take the area around its rarest method names
    marks = [x for js in ('moveRelative', 'dropSelectedItem', 'stopBreakingBlock', 'lookAtLocation') for x in refs_of(js)]
    need(marks, 'SimulatedPlayer script binding')
    reg_lo, reg_hi = min(marks) - 0x2000, max(marks) + 0x2000
    print('script binding registration around %#x..%#x' % (reg_lo, reg_hi))
    lambdas = sorted({imm(x.op_str) for x in lib.dis(reg_lo, (reg_hi - reg_lo) // 4) if x.mnemonic == 'adr'})
    lam_of = {}
    for js, key in names.items():
        found = collections.Counter()
        for ref in refs_of(js):
            if not reg_lo <= ref < reg_hi:
                continue
            lam = None
            # 1.21.130: a name passed as a pointer (adrp/add x8) comes right after its lambda's adr x8;
            # one copied into a std::string (x9) has the adr after it, as in the other builds
            reg = lib.dis(ref, 1)[0].op_str.split(',')[0]
            for x in lib.dis(ref - 32, 8):
                if x.mnemonic == 'adr' and reg == 'x8' and x.op_str.startswith('x8,'):
                    lam = imm(x.op_str)
            for x in [] if lam is not None else lib.dis(ref + 4, 400):
                if x.mnemonic == 'adr':
                    lam = imm(x.op_str)
                    break
            if lam is None:
                continue
            lam_of.setdefault(key, lam)
            nxt = [t for t in lambdas if t > lam]  # stop at the next lambda (1.21.130 packs them tight)
            n = min(0x60, (min(nxt) - lam) // 4) if nxt else 0x60
            cs = lib.calls(lam, n)
            if key == 'rotate_body':
                if cs:
                    found[cs[0]] += 1
                continue
            inside = [c for c in cs if lo <= c < hi]
            if inside:
                found[inside[0]] += 1  # the lambda's own call comes first; later ones belong to the next lambda
        if not found and key in ('stop_moving', 'stop_destroying', 'stop_interacting', 'stop_using_item', 'drop_selected',
                                 'respawn', 'local_move', 'set_item'):
            r[key] = 0  # 1.21.130 inlines these into the binding: the bot does without (see bot/BotMod.cpp)
            notes.append(f'check: {js} is inlined (0)')
            print(f'{js:18s} -> inlined')
            continue
        need(found, f'script method {js}')
        if key == 'rotate_body':
            r['get_rot_fn'] = found.most_common(1)[0][0]
            continue
        r[key] = found.most_common(1)[0][0]
        extra = '' if len(found) == 1 else '  (others: %s)' % [hex(k) for k in found if k != r[key]]
        print(f'{js:18s} ->', hex(r[key]), extra)
        if len(found) > 1:
            notes.append(f'check: {js} had more than one candidate')

    # Player::setSelectedSlot: simulateSetItem calls it with the slot when slot <= 8
    ins = lib.dis(r['set_item'], 40) if r['set_item'] else []
    if not r['set_item'] and 'set_item' in lam_of:  # 1.21.130: inlined; with select set: mov x0, <player>; mov w1, <slot>; bl
        body = lib.dis(lam_of['set_item'], 0x60)
        for k, x in enumerate(body[2:], 2):
            if x.mnemonic == 'bl' and body[k - 1].op_str.startswith('w1, w') and body[k - 2].op_str.startswith('x0, x'):
                r['set_selected_slot'] = int(x.op_str[1:], 16)
                break
    for k, x in enumerate(ins):
        if x.mnemonic == 'cmp' and x.op_str.endswith('#8'):
            for y in ins[k:k + 8]:
                if y.mnemonic == 'bl':
                    r['set_selected_slot'] = int(y.op_str[1:], 16)
                    break
            break
    if 'set_selected_slot' not in r:  # 1.26.45/52: (this, item, bool select, slot): tbz w<select>, then bl
        for k, x in enumerate(ins):
            if x.mnemonic == 'tbz' and x.op_str.split(',')[1].strip() == '#0':
                for y in ins[k + 1:k + 5]:
                    if y.mnemonic == 'bl':
                        r['set_selected_slot'] = int(y.op_str[1:], 16)
                        break
                break
    need('set_selected_slot' in r, 'setSelectedSlot')
    print('Player::setSelectedSlot', hex(r['set_selected_slot']))

    # Actor rotation / position members: getRotation is `ldr x0, [x0, #R]; ret`, getPosition sits just before it
    ins = lib.dis(r['get_rot_fn'], 2)
    if ins[0].op_str.startswith('x0, [x0, #') and ins[1].mnemonic == 'ret':
        r['rot'] = imm(ins[0].op_str)
    else:  # 1.21.130: getRotation inlined in the rotateBody lambda (the player is x1 there): ldr xN, [x1, #R]
        loads = [x for x in lib.dis(lam_of.get('rotate_body', 0), 12) if x.mnemonic == 'ldr' and ', [x1, #' in x.op_str]
        need(loads, 'getRotation shape')
        r['rot'] = imm(loads[0].op_str)
        notes.append('check: getRotation is inlined; rotation member read from the rotateBody lambda')
    pos = None
    for back in range(1, 12):
        ins = lib.dis(r['get_rot_fn'] - 4 * back, 2)
        if ins[0].mnemonic == 'ldr' and ins[0].op_str.startswith('x0, [x0, #') and ins[1].mnemonic == 'ret':
            pos = imm(ins[0].op_str)
            break
    if pos is None:  # 1.26.45: no getter there; the position sits 0x10 before the rotation in every known build
        pos = r['rot'] - 0x10
        notes.append('check: no getPosition next to getRotation; took rotation - 0x10')
    r['pos'] = pos
    print('Actor: position at *(+%#x), rotation at *(+%#x)' % (r['pos'], r['rot']))
    notes.append('check: position member is a guess from the getter next to getRotation (1.26.66: +0x228 / +0x238)')

    # Player: does it play on this device? ServerPlayer's constructor is told as its 7th argument (w6), hands that on
    # to Player's (w4), and Player keeps it in a byte.
    ctor = [f for f in {lib.func_start(x) for x in lib.adrp_add_refs(vtable_set_by(lib, r['player_dtor']))}
            if f != r['player_dtor']]
    need(len(ctor) == 1, 'ServerPlayer constructor')
    handed = [t for t in follow_flag(lib, ctor[0], 'w6', 60)[1]]
    need(len(handed) == 1, 'Player constructor')
    kept = follow_flag(lib, handed[0], 'w4', 700)[0]
    need(len(kept) == 1, 'the byte the hosting flag is kept in')
    r['hosting'] = kept[0]
    print('Player: hosts this world at +%#x' % r['hosting'])
    saved = saved_as_local(lib, r['hosting'])
    notes.append('check: the hosting flag +%#x is %sasked where the game picks "~local_player" for a save' % (
        r['hosting'], '' if saved else 'NOT '))

    # what the bot does itself for the inlined methods (bot/BotMod.cpp Inlined), read from their binding lambdas
    inl = None
    if any(r[k] == 0 for k in ('stop_moving', 'stop_using_item', 'stop_interacting', 'drop_selected', 'respawn')):
        def body(key):
            lam = lam_of.get(key)
            if lam is None:
                return []
            nxt = [t for t in lambdas if t > lam]
            return lib.dis(lam, min(0x80, (min(nxt) - lam) // 4) if nxt else 0x80)

        def imms(ins, mn, pat):  # the immediates of the instructions `mn` whose operands match pat, in order
            return [int(m.group(1), 16) for x in ins if x.mnemonic == mn
                    for m in [re.fullmatch(pat, x.op_str)] if m]

        def addrs(ins):  # adrp + add pairs
            return [imm(a.op_str) + imm(b.op_str) for a, b in zip(ins, ins[1:])
                    if a.mnemonic == 'adrp' and b.mnemonic == 'add' and b.op_str.startswith(a.op_str.split(',')[0])]
        sm, su, si, ds, rs = (body(k) for k in ('stop_moving', 'stop_using_item', 'stop_interacting', 'drop_selected',
                                                 'respawn'))
        X = r'(0x[0-9a-f]+)'
        try:
            gm = [k for k, x in enumerate(su) if x.mnemonic == 'ldr' and re.fullmatch(r'x0, \[x2\d, #0x\w+\]', x.op_str)][0]
            inl = [
                imms(sm, 'add', rf'x1, x1, #{X}')[0], imms(sm, 'ldr', rf'w8, \[x1, #{X}\]')[0], *addrs(sm)[:2],
                imms(su, 'ldr', rf'x8, \[x8, #{X}\]')[0] // 8, imm(su[gm].op_str),
                imms(su[gm:], 'ldr', rf'x8, \[x8, #{X}\]')[0] // 8, imms(su, 'add', rf'x1, x1, #{X}')[0],
                imms(si, 'ldr', rf'x9, \[x9, #{X}\]')[0] // 8,
                imms(ds, 'ldr', rf'x9, \[x1, #{X}\]')[0], imms(ds, 'ldrb', rf'w10, \[x9, #{X}\]')[0],
                imms(ds, 'ldr', rf'x0, \[x9, #{X}\]')[0], imms(ds, 'ldr', rf'w1, \[x9, #{X}\]')[0],
                imms(ds, 'ldr', rf'x8, \[x8, #{X}\]')[0] // 8, imms(ds, 'ldr', rf'x8, \[x9, #{X}\]')[0] // 8,
                imms(ds, 'ldr', rf'x8, \[x8, #{X}\]')[1] // 8, addrs(ds)[0],
                imms(rs, 'ldr', rf'x8, \[x8, #{X}\]')[0] // 8, imms(rs, 'strb', rf'w9, \[x1, #{X}\]')[0],
                imms(rs, 'strb', rf'wzr, \[x1, #{X}\]')[0], imms(rs, 'add', rf'x9, x1, #{X}')[0],
                imms(rs, 'str', rf'd1, \[x1, #{X}\]')[0],
            ]
        except IndexError:
            notes.append('check: could not read the Inlined values from the binding lambdas; read them by hand')
        notes.append('check: Inlined (move/index, isAlive, GameMode release, inventory, respawn) read from the binding '
                     'lambdas; compare with versions/1.21.130/Bot.h')

    # versions/<version>/Bot.h
    ident = version.replace('.', '_')
    out = ['#pragma once',
           f'// TechKi 假人在 {version} 里用到的地址（文件 VA）：tools/port_bot.py 打印的。每一项是什么见 bot/BotData.h。']
    if inl:
        out.append('// 好几个模拟玩家的函数内联进了脚本绑定（下面是 0 的那些）：见 Inlined。')
    out += ['', '#include "bot/BotData.h"', '', 'namespace techki::bot {', '']
    if inl:
        out += [f'inline constexpr Inlined kInlined_{ident} = {{',
                '    %#x, %#x, %#x, %#x, %#x / 8, %#x, %#x / 8, %#x, %#x / 8,' % (
                    *inl[:4], inl[4] * 8, inl[5], inl[6] * 8, inl[7], inl[8] * 8),
                '    %#x, %#x, %#x, %#x, %#x / 8, %#x / 8, %#x / 8, %#x,' % (
                    *inl[9:13], inl[13] * 8, inl[14] * 8, inl[15] * 8, inl[16]),
                '    %#x / 8, %#x, %#x, %#x, %#x, %s,' % (
                    inl[17] * 8, *inl[18:22], 'true' if r.get('dim_ref') else 'false'),
                '};', '']
    fields = ['handle', 'get_server_player', 'on_tick', 'create', 'sim_dtor', 'sim_vt', 'set_selected_slot', 'get_dim',
              'jump', 'local_move', 'stop_moving', 'attack', 'use_item_in_slot', 'interact', 'stop_destroying',
              'stop_interacting', 'stop_using_item', 'drop_selected', 'disconnect', 'respawn', 'look_at', 'player_dtor']
    out += [f'inline constexpr Build kBuild_{ident} = {{',
            f'    "{version}",',
            '    "%s",' % r['note'][16:].hex(),
            '    %#x,' % r['note_va'],
            *wrap(['%#x' % r[f] if r[f] else '0' for f in fields]),
            '    %#x, %#x, %#x, %#x, %#x, %#x, %#x, %#x, 22, %s,' % (
                r['snh_level'], r['level_get_nec'], r['nec_off'], r['sub_off'], r['cmd_off'], r['pos'], r['rot'],
                r['hosting'],
                f'&kInlined_{ident}' if inl else 'nullptr'),
            '};', '', '}  // namespace techki::bot']
    put_file(version, 'Bot.h', out, write)
    if notes:
        print()
        for n in notes:
            print(n)


if __name__ == '__main__':
    main()
