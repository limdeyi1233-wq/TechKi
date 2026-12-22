#!/usr/bin/env python3
"""Finds the game addresses TechKi's 灵魂出窍 (src/game/SoulFreecam.cpp) needs in a libminecraftpe.so build.

Usage: tools/port_soul.py path/to/libminecraftpe.so

Needs pyelftools, capstone and numpy (same as tools/port_bot.py, whose Lib it uses). Everything is found
from RTTI names (the camera / input systems' StrictTickingSystemFunctionAdapter<...> classes, LocalPlayer,
GameMode, ClientInstance, CameraAPI, LoopbackPacketSender), option names and constants in the code.
A build without RTTI class names (1.26.71) gets those vtables from the version's own files,
.vtables in versions/<version>/TechKi.h and the adapters in versions/<version>/SystemAdapters.txt:
  tools/port_soul.py path/to/libminecraftpe.so --known 1.26.71
(or one at a time: --vt 11LocalPlayer=0x13bc81f0; an adapter by its class and method,
--vt 15CameraBobSystem4tick=0x139e2070). Prints the .soul part of versions/<version>/TechKi.h and the checks it
made on the layouts SoulFreecam.cpp assumes; read them, and test in game.
"""
import os
import re
import sys

import numpy as np

sys.path.insert(0, __file__.rsplit('/', 1)[0])
from port_bot import VT_OVERRIDE, Lib, imm  # noqa: E402

ADAPTER = b'34StrictTickingSystemFunctionAdapter'
# camera systems that set the camera position (the soul's position is written back after each of them)
WRITERS = [('15CameraBobSystem', '4tick'), ('23CameraSetPositionSystem', '18cameraSetPosSystem'),
           ('34CameraShakeApplyToCameraSystemUtil', '29_tickCameraShakeApplyToCamera'),
           ('18CameraSplineSystem', '5_tick'), ('18CameraTargetSystem', '18cameraTargetSystem'),
           ('22StationaryCameraSystem', '22stationaryCameraSystem'), ('21CameraAvoidanceSystem', '4tick'),
           ('17CameraBlendSystem', '5_tick')]
MAX_WRITERS = 9
GUARD_SLOTS = [2, 3, 4, 6, 7, 8, 12, 13, 14, 15, 16]  # GameMode / SurvivalMode: the player's actions
H_UPFC_COMPONENT = 0x31A824ED   # VanillaCamera::UpdatePlayerFromCameraComponent (read by UpdatePlayerFromCamera)
H_MOVE_INPUT = 0x018B1887       # MoveInputComponent
H_RENDER_PLAYER = 0x838D12E1    # MinecraftCamera::CameraRenderPlayerModelComponent


def fail(what):
    sys.exit(f'FAILED: {what}')


def load_known(version):
    """{mangled name: [vtable, ...]} from versions/<version>/ (a version without RTTI class names)."""
    folder = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'versions', version)
    out = {}
    with open(os.path.join(folder, 'TechKi.h'), encoding='utf-8') as f:
        m = re.search(r'\.vtables = \{(.*?)\n    \},', f.read(), re.S)
    if not m:
        fail(f'no .vtables in {folder}/TechKi.h')
    for name, va in re.findall(r'\{"([^"]+)",\s*(0x[0-9a-fA-F]+)\}', m.group(1)):
        out.setdefault(name, []).append(int(va, 16))
    adapters = os.path.join(folder, 'SystemAdapters.txt')
    if os.path.exists(adapters):
        with open(adapters, encoding='utf-8') as f:
            for line in f:
                if line.strip() and not line.startswith('#'):
                    name, va = line.split()
                    out.setdefault(name, []).append(int(va, 16))
    return out


class Soul:
    def __init__(self, lib):
        self.L = lib
        self.notes = []

    # ---- RTTI ----
    def vtables_of_name_at(self, sa):
        """Vtables whose typeinfo names the string at sa (offset-to-top 0)."""
        L = self.L
        out = []
        for slot in L.byaddend.get(sa, []):
            ti = slot - 8
            out += [s + 8 for s in L.byaddend.get(ti, []) if (s - 8) not in L.rel]
        return sorted(set(out))

    def adapter_vtables(self, cls, method):
        """StrictTickingSystemFunctionAdapter<&cls::method...> vtables (the name may be the tail of a longer string)."""
        L = self.L
        key = f'IXadL_ZN{cls}{method}'.encode()
        if f'{cls}{method}' in VT_OVERRIDE:
            return VT_OVERRIDE[f'{cls}{method}']
        out = []
        for name, vts in VT_OVERRIDE.items():  # --known: full adapter names
            if re.match(re.escape(ADAPTER) + rb'[^\0]{0,120}?' + re.escape(key), name.encode()):
                out += vts
        if out:
            return sorted(set(out))
        for m in re.finditer(re.escape(ADAPTER) + rb'[^\0]{0,120}?' + re.escape(key), L.data):
            sa = L.va_of_off(m.start())
            if sa is not None:
                out += self.vtables_of_name_at(sa)
        return sorted(set(out))

    def class_vtable(self, name, slot_needed):
        vts = [v for v in self.L.vtables(name, raw=True) if self.L.slot(v, slot_needed)]
        if not vts:  # the name is the tail of a longer string (1.26.66 8GameMode): any exact "name\0"
            for m in re.finditer(re.escape(name.encode() + b'\0'), self.L.data):
                sa = self.L.va_of_off(m.start())
                vts += [v for v in self.vtables_of_name_at(sa) if self.L.slot(v, slot_needed)] if sa else []
        if not vts:
            fail(f'vtable of {name}')
        return vts[0]

    # ---- code ----
    def flen(self, fn):
        L = self.L
        L.func_start(fn)
        st = L._starts
        i = int(np.searchsorted(st, fn, side='right'))
        return int(st[i] - fn) // 4 if i < len(st) else 0

    def body(self, fn, cap=4000):
        n = min(self.flen(fn) or cap, cap)
        return self.L.dis(fn, n)

    def resolve(self, fn):
        ins = self.L.dis(fn, 1)
        if ins and ins[0].mnemonic == 'b' and ins[0].op_str.startswith('#'):
            return int(ins[0].op_str[1:], 16)
        return fn

    def has_hash(self, ins, h):
        lo, hi = '#%#x' % (h & 0xffff), '#%#x, lsl #16' % (h >> 16)
        regs = {x.op_str.split(',')[0] for x in ins if x.mnemonic == 'mov' and x.op_str.endswith(', ' + lo)}
        return any(x.mnemonic == 'movk' and x.op_str.split(',')[0] in regs and x.op_str.endswith(hi) for x in ins)

    def tails(self, f, ins):
        """Targets of tail calls (`b` out of the function)."""
        end = f + 4 * len(ins)
        return sorted({imm(x.op_str) for x in ins if x.mnemonic == 'b' and x.op_str.startswith('#')
                       and not f <= imm(x.op_str) < end})

    def lambdas(self, ins):
        return sorted({imm(x.op_str) for x in ins if x.mnemonic == 'adr'})

    def run(self):
        L, r = self.L, {}
        # UpdatePlayerFromCamera: the adapter's tick calls it; it reads UpdatePlayerFromCameraComponent
        vts = self.adapter_vtables('32UpdatePlayerFromCameraSystemUtil', '27_tickUpdatePlayerFromCamera')
        if len(vts) != 1:
            fail('UpdatePlayerFromCamera adapter')
        tick = L.slot(vts[0], 6)
        # called from the tick (1.26.66), or from a lambda the tick passes on that tail-calls it (1.26.71)
        todo, seen, cands = [tick], set(), []
        for depth in range(3):
            nxt = []
            for f in todo:
                if f in seen:
                    continue
                seen.add(f)
                ins = self.body(f, 1500)
                outs = [self.resolve(c) for c in L.calls(f, len(ins))] + self.lambdas(ins) + self.tails(f, ins)
                for c in outs:
                    if c not in cands and self.has_hash(self.body(c, 400), H_UPFC_COMPONENT):
                        cands.append(c)
                nxt += outs
            todo = nxt
            if cands:
                break
        if len(cands) > 1:  # it takes the player in x2 and keeps it
            cands = [c for c in cands if any(x.mnemonic == 'mov' and re.fullmatch(r'x\d+, x2', x.op_str)
                                             for x in L.dis(c, 24))]
        if len(cands) != 1:
            fail(f'UpdatePlayerFromCamera candidates {[hex(c) for c in cands]}')
        r['upfc'] = cands[0]
        first = L.dis(r['upfc'], 24)
        if not any(x.mnemonic == 'mov' and re.fullmatch(r'x\d+, x2', x.op_str) for x in first):
            self.notes.append('check: UpdatePlayerFromCamera does not keep x2 (the player) in the first instructions')
        print('UpdatePlayerFromCamera', hex(r['upfc']), '(adapter tick %#x)' % tick)

        # camera position writers
        r['writers'] = []
        for cls, m in WRITERS:
            vts = self.adapter_vtables(cls, m)
            if not vts:
                self.notes.append(f'check: no {cls[2:]} adapter')
            for v in vts:
                r['writers'].append(L.slot(v, 6))
                print('writer %-36s %#x' % (cls.lstrip('0123456789'), L.slot(v, 6)))
        if len(r['writers']) > MAX_WRITERS:
            fail('more camera writers than kSoulMaxWriters')

        # CameraComponent layout: CameraFlyMoveSystem moves +0x38 of 0x118-byte components
        fly = self.adapter_vtables('19CameraFlyMoveSystem', '5_tick')
        size = store = False  # somewhere in the tick and two levels of callees (1.26.45/52 iterate in helpers)
        todo, seen = [L.slot(v, 6) for v in fly], set()
        for depth in range(3):
            nxt = []
            for f in todo:
                if f in seen:
                    continue
                seen.add(f)
                ins = self.body(f, 600)
                size |= any(x.op_str.endswith('#0x118') for x in ins)
                store |= any(x.mnemonic.startswith('st') and x.op_str.endswith(', #0x38]') and 'sp' not in x.op_str
                             for x in ins)
                nxt += sorted(set(L.calls(f, len(ins)))) + self.lambdas(ins) + self.tails(f, ins)
            todo = nxt
        ok = size and store
        print('CameraComponent: 0x118 bytes, position +0x38:', 'ok' if ok else 'NOT FOUND')
        if not ok:
            self.notes.append('check: CameraComponent size / position (+0x38) not confirmed in CameraFlyMoveSystem')

        # visibility (see the body in first person): its tick; the sparse-set insert it uses for the tag
        vis = self.adapter_vtables('28CameraPlayerVisibilitySystem', '5_tick')
        if len(vis) != 1:
            fail('CameraPlayerVisibilitySystem adapter')
        r['vis'] = L.slot(vis[0], 6)
        push = set()
        todo, seen = [r['vis']], set()
        for depth in range(3):
            nxt = []
            for f in todo:
                if f in seen:
                    continue
                seen.add(f)
                ins = self.body(f, 1500)
                for k, x in enumerate(ins):
                    if x.mnemonic == 'bl':
                        before = ' ; '.join(y.op_str for y in ins[max(0, k - 5):k])
                        if 'w2, wzr' in before and 'x3, xzr' in before:
                            push.add(self.resolve(int(x.op_str[1:], 16)))
                nxt += [self.resolve(c) for c in L.calls(f, len(ins))] + self.lambdas(ins) + self.tails(f, ins)
            todo = nxt
        if len(push) != 1:
            fail(f'sparse-set insert in CameraPlayerVisibilitySystem {[hex(p) for p in push]}')
        r['push'] = push.pop()
        print('CameraPlayerVisibilitySystem tick %#x, sparse insert %#x' % (r['vis'], r['push']))

        # input: ClientInputUpdateSystemInternal tick (its lambda writes MoveInputComponent +0x24)
        r['input'] = L.slot(self.class_vtable('31ClientInputUpdateSystemInternal', 6), 6)
        lam = self.lambdas(self.body(r['input']))
        ok = any(x.mnemonic == 'stp' and re.fullmatch(r's0, s1, \[x\d+, #0x24\]', x.op_str)
                 for f in lam for x in self.body(f, 1500))
        print('ClientInputUpdateSystemInternal tick %#x, writes the move vector +0x24:' % r['input'], 'ok' if ok else '?')
        if not ok:
            self.notes.append('check: the input tick\'s lambdas do not write MoveInputComponent +0x24')

        # /fc: LoopbackPacketSender::send
        r['send'] = L.slot(self.class_vtable('20LoopbackPacketSender', 3), 3)
        print('LoopbackPacketSender::send', hex(r['send']))

        # ClientInstance::update: the slot that draws the "textures/ui/pointer" cursor (24 in 1.26.66, 11 in 1.26.71)
        ci = self.class_vtable('14ClientInstance', 24)
        refs = set()
        for m in re.finditer(re.escape(b'\0textures/ui/pointer\0'), L.data):
            refs |= set(L.adrp_add_refs(L.va_of_off(m.start() + 1)))
        found, s = [], 0
        while L.slot(ci, s) is not None:
            f = L.slot(ci, s)
            if any(f <= a < f + 4 * self.flen(f) for a in refs):
                found.append(s)
            s += 1
        if len(found) != 1:
            fail(f'ClientInstance::update (slots using textures/ui/pointer: {found})')
        best = found[0]
        r['client_update'] = L.slot(ci, best)
        print('ClientInstance::update slot %d %#x (%d instructions)' % (best, r['client_update'],
                                                                         self.flen(r['client_update'])))

        # getMoveInput: CameraAPI slot 8 starts ldr x0, [x0, #8] (the ClientInstance), then either
        # bl getMoveInput (1.26.x) or ldr x8, [x0]; ldr x8, [x8, #S]; blr x8 (inlined; S = the entity slot)
        api = L.slot(self.class_vtable('9CameraAPI', 8), 8)
        ins = L.dis(api, 16)
        r['get_move'], r['ctx_slot'] = 0, 0
        for k, x in enumerate(ins):
            if x.mnemonic == 'bl':
                r['get_move'] = int(x.op_str[1:], 16)
                break
            if x.mnemonic == 'blr':
                r['ctx_slot'] = imm(ins[k - 1].op_str) // 8
                break
        if r['get_move']:
            g = L.dis(r['get_move'], 12)
            slot = [imm(x.op_str) // 8 for x in g if x.mnemonic == 'ldr' and re.fullmatch(r'x8, \[x8, #0x\w+\]', x.op_str)]
            r['ctx_slot'] = slot[0] if slot else 0
        whole = self.body(r['get_move'] or api, 200)
        ok = self.has_hash(whole, H_MOVE_INPUT) and any(x.op_str.endswith('#0x64') for x in whole)
        print('getMoveInput %s, ClientInstance entity slot %d; MoveInputComponent hash/size 0x64:' %
              (hex(r['get_move']) if r['get_move'] else 'inlined', r['ctx_slot']), 'ok' if ok else '?')
        if not ok:
            self.notes.append('check: MoveInputComponent hash or size (0x64) not seen in getMoveInput')

        # hide hand / HUD: the option getters (OptionRegistry) for gfx_hidehud / gfx_hidehand
        for key, opt in (('hide_hud', 'gfx_hidehud'), ('hide_hand', 'gfx_hidehand')):
            oid = None
            for m in re.finditer(re.escape(b'\0' + opt.encode() + b'\0'), L.data):
                for ref in L.adrp_add_refs(L.va_of_off(m.start() + 1)):
                    for x in L.dis(ref, 20):
                        if x.mnemonic == 'mov' and re.fullmatch(r'w1, #0x[0-9a-f]+', x.op_str):
                            oid = imm(x.op_str)
                            break
            if oid is None:
                fail(f'option id of {opt}')
            enc = 0x52800001 | (oid << 5)
            fns = set()
            for i in np.nonzero(L.w == enc)[0]:
                a = int(L.pcs[i])
                near = ' ; '.join(x.op_str for x in L.dis(a - 16, 12))
                f = L.func_start(a)
                if 'x8, [x8, #0x10]' in near and f in L.byaddend and a - f <= 0x20:  # a small getter
                    fns.add(f)
            if len(fns) != 1:
                fail(f'{opt} getter {[hex(f) for f in fns]}')
            r[key] = fns.pop()
            print('%s (option %#x) getter %#x' % (opt, oid, r[key]))

        # LocalPlayer::handleEntityEvent: and w8, w1, #0xff; switch on 2 (hurt), 0x23, ...
        lp = self.class_vtable('11LocalPlayer', 69)
        found = []
        for s in range(50, 110):
            f = L.slot(lp, s)
            if not f:
                continue
            ins = self.body(f, 400)
            if any(x.mnemonic == 'and' and x.op_str.endswith('w1, #0xff') for x in ins[:16]) and \
                    any(x.op_str.endswith(', #0x23') and x.mnemonic == 'cmp' for x in ins) and \
                    any(x.op_str.endswith(', #2') and x.mnemonic == 'cmp' for x in ins):
                found.append((s, f))
        if len(found) != 1:
            fail(f'LocalPlayer::handleEntityEvent {found}')
        r['entity_event'] = found[0][1]
        print('LocalPlayer::handleEntityEvent slot %d %#x' % found[0])

        # GameMode / SurvivalMode
        r['gm'] = self.class_vtable('8GameMode', 16)
        r['surv'] = self.class_vtable('12SurvivalMode', 16)
        r['gm_slots'] = [L.slot(r['gm'], s) for s in GUARD_SLOTS]
        r['surv_slots'] = [L.slot(r['surv'], s) for s in GUARD_SLOTS]
        same = [s for s, a, b in zip(GUARD_SLOTS, r['gm_slots'], r['surv_slots']) if a == b]
        print('GameMode %#x, SurvivalMode %#x; SurvivalMode keeps GameMode\'s slots %s (1.26.66: [4, 8])' %
              (r['gm'], r['surv'], same))
        if same != [4, 8]:
            self.notes.append('check: SurvivalMode overrides other GameMode slots than in 1.26.66')
        return r


def main():
    args = sys.argv[1:]
    while '--known' in args:
        i = args.index('--known')
        VT_OVERRIDE.update(load_known(args[i + 1]))
        del args[i:i + 2]
    while '--vt' in args:
        i = args.index('--vt')
        k, v = args[i + 1].split('=')
        VT_OVERRIDE[k] = [int(x, 16) for x in v.split(',')]
        del args[i:i + 2]
    lib = Lib(args[0])
    s = Soul(lib)
    r = s.run()
    w = r['writers'] + [0] * (MAX_WRITERS - len(r['writers']))
    hexes = lambda v: ', '.join('%#x' % x if x else '0' for x in v)  # noqa: E731

    def rows(name, v, first):  # two rows, the second under the first
        head = '        .%s = {' % name
        return [head + hexes(v[:first]) + ',', ' ' * len(head) + hexes(v[first:]) + '},']
    print('\n// ---- in versions/<version>/TechKi.h ----')
    print('\n'.join([
        '    .soul = {',
        '        .upfc = %#x,' % r['upfc'],
        *rows('writers', w, 5),
        '        .inputTick = %#x, .send = %#x, .clientUpdate = %#x,' % (r['input'], r['send'], r['client_update']),
        '        .getMoveInput = %s, .clientEntitySlot = %d,' % (hexes([r['get_move']]), r['ctx_slot']),
        '        .hideHud = %#x, .hideHand = %#x, .visTick = %#x, .sparsePush = %#x,' % (
            r['hide_hud'], r['hide_hand'], r['vis'], r['push']),
        '        .entityEvent = %#x,' % r['entity_event'],
        '        .gameModeVt = %#x, .survivalVt = %#x,' % (r['gm'], r['surv']),
        *rows('gameModeSlots', r['gm_slots'], 6),
        *rows('survivalSlots', r['surv_slots'], 6),
        '    },']))
    for n in s.notes:
        print(n)


if __name__ == '__main__':
    main()
