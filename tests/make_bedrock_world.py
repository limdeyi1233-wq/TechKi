#!/usr/bin/env python3
"""Writes tests/data/bedrock_world.mcworld: a small Bedrock world for the .mcworld / .mctemplate reader.

The database is written by LevelDB itself (pip install plyvel): tables and a log, a key written twice and a
deleted key. One more table, written here, is compressed with raw deflate like Bedrock's.

Layout (overworld): superflat ground (bedrock, dirt, dirt, grass at y -64..-61) in chunks 0..2 x 0..2; on it in
chunk (0, 0): redstone wire (2,-60,3), a piston facing north (3,-60,3), a chest with 5 diamonds (4,-60,3), an oak
slab holding water (5,-60,3); glass (22,-60,3) in chunk (1, 0) from the deflate table; whole sub-chunks of glass
at y -48..-33 over chunks (0, 0) and (1, 0) (one block, palette size written and not); gold at y -32..-17 over
chunk (0, 0), deleted; a stone brick far away in chunk (20, 20). The build's box: x 0..31, y -60..-33, z 0..15.
"""
import io
import os
import shutil
import struct
import sys
import tempfile
import zipfile
import zlib

import plyvel


def nbt_string(s):
    b = s.encode()
    return struct.pack('<H', len(b)) + b


def nbt_tag(kind, name, payload):
    return bytes([kind]) + nbt_string(name) + payload


def nbt_compound(name, items):
    return nbt_tag(10, name, b''.join(items) + b'\x00')


def nbt_int(name, v):
    return nbt_tag(3, name, struct.pack('<i', v))


def nbt_byte(name, v):
    return nbt_tag(1, name, struct.pack('<b', v))


def nbt_str(name, v):
    return nbt_tag(8, name, nbt_string(v))


def block(name, states=()):
    return nbt_compound('', [nbt_str('name', name), nbt_compound('states', list(states)), nbt_int('version', 18100000)])


def storage(palette, cells, size_written=True):
    """One block layer: palette (NBT entries), cells {(x, y, z): palette index}; the rest is entry 0."""
    if len(palette) == 1:
        return bytes([0]) + (struct.pack('<I', 1) if size_written else b'') + palette[0]
    bits = next(b for b in (1, 2, 3, 4, 5, 6, 8, 16) if (1 << b) >= len(palette))
    per = 32 // bits
    words = [0] * ((4096 + per - 1) // per)
    for (x, y, z), v in cells.items():
        i = (x << 8) | (z << 4) | y
        words[i // per] |= v << ((i % per) * bits)
    return bytes([bits << 1]) + struct.pack('<%dI' % len(words), *words) + struct.pack('<I', len(palette)) + b''.join(palette)


def sub_chunk(sy, layers):
    return bytes([9, len(layers), sy & 0xff]) + b''.join(layers)


def key(cx, cz, tag, sy=None):
    k = struct.pack('<iib', cx, cz, tag)
    return k + (struct.pack('<b', sy) if sy is not None else b'')


GROUND = [block('minecraft:bedrock'), block('minecraft:dirt'), block('minecraft:grass_block'), block('minecraft:air')]


def ground_cells():
    cells = {}
    for x in range(16):
        for z in range(16):
            cells[(x, 0, z)] = 0
            cells[(x, 1, z)] = 1
            cells[(x, 2, z)] = 1
            cells[(x, 3, z)] = 2
            for y in range(4, 16):
                cells[(x, y, z)] = 3
    return cells


def build_chunk(extra):
    """Chunk (0, 0), sub-chunk -4: the ground and the build, as two layers (blocks, water)."""
    palette = list(GROUND)
    cells = ground_cells()
    for (x, y, z), b in extra.items():
        palette.append(b)
        cells[(x, y, z)] = len(palette) - 1
    water = storage([block('minecraft:air'), block('minecraft:water', [nbt_int('liquid_depth', 0)])],
                    {(5, 4, 3): 1})
    return sub_chunk(-4, [storage(palette, cells), water])


def deflate_table(entries):
    """A one-block LevelDB table, the block compressed with raw deflate (type 4), like Bedrock writes them."""
    body = b''
    for k, v in entries:
        body += encode_varint(0) + encode_varint(len(k)) + encode_varint(len(v)) + k + v
    body += struct.pack('<II', 0, 1)  # restart at 0, one restart
    comp = zlib.compressobj(9, zlib.DEFLATED, -15)
    packed = comp.compress(body) + comp.flush()
    out = packed + bytes([4]) + b'\0\0\0\0'
    data_handle = encode_varint(0) + encode_varint(len(packed))
    meta = struct.pack('<II', 0, 1)
    meta_off = len(out)
    out += meta + bytes([0]) + b'\0\0\0\0'
    index = bytes([0]) + bytes([len(entries[-1][0])]) + encode_varint(len(data_handle)) + entries[-1][0] + data_handle
    index += struct.pack('<II', 0, 1)
    index_off = len(out)
    out += index + bytes([0]) + b'\0\0\0\0'
    footer = encode_varint(meta_off) + encode_varint(len(meta)) + encode_varint(index_off) + encode_varint(len(index))
    footer = footer.ljust(40, b'\0') + struct.pack('<Q', 0xdb4775248b80fb57)
    return out + footer


def encode_varint(v):
    out = b''
    while True:
        b = v & 0x7f
        v >>= 7
        if v:
            out += bytes([b | 0x80])
        else:
            return out + bytes([b])


def main(out_path):
    tmp = tempfile.mkdtemp()
    try:
        db_dir = os.path.join(tmp, 'db')
        db = plyvel.DB(db_dir, create_if_missing=True, compression=None)
        for cx in range(3):
            for cz in range(3):
                if (cx, cz) != (0, 0):
                    db.put(key(cx, cz, 0x2f, -4), sub_chunk(-4, [storage(GROUND, ground_cells())]))
        # Written first with gold, then again (in the log) without: the second write counts.
        db.put(key(0, 0, 0x2f, -4), build_chunk({(2, 4, 3): block('minecraft:gold_block')}))
        db.put(key(0, 0, 0x2f, -2), sub_chunk(-2, [storage([block('minecraft:gold_block')], {})]))
        db.put(key(20, 20, 0x2f, -4), sub_chunk(-4, [storage([block('minecraft:air'), block('minecraft:stone_bricks')],
                                                            {(0, 4, 0): 1})]))
        db.put(b'~local_player', b'\x0a\x00\x00\x00')
        db.compact_range()
        db.put(key(0, 0, 0x2f, -4), build_chunk({
            (2, 4, 3): block('minecraft:redstone_wire', [nbt_int('redstone_signal', 0)]),
            (3, 4, 3): block('minecraft:piston', [nbt_int('facing_direction', 3)]),
            (4, 4, 3): block('minecraft:chest', [nbt_str('minecraft:cardinal_direction', 'south')]),
            (5, 4, 3): block('minecraft:oak_slab', [nbt_str('minecraft:vertical_half', 'bottom')]),
        }))
        db.delete(key(0, 0, 0x2f, -2))
        db.put(key(0, 0, 0x2f, -3), sub_chunk(-3, [storage([block('minecraft:glass')], {})]))
        db.put(key(1, 0, 0x2f, -3), sub_chunk(-3, [storage([block('minecraft:glass')], {}, size_written=False)]))
        chest = nbt_compound('', [nbt_str('id', 'Chest'), nbt_int('x', 4), nbt_int('y', -60), nbt_int('z', 3),
                                  nbt_tag(9, 'Items', bytes([10]) + struct.pack('<i', 1) +
                                          nbt_str('Name', 'minecraft:diamond') + nbt_byte('Count', 5) +
                                          nbt_byte('Slot', 0) + b'\x00')])
        db.put(key(0, 0, 0x31), chest)
        db.close()
        # Chunk (1, 0) again with glass at (22, -60, 3), in the deflate table (sequence above the rest).
        cells = ground_cells()
        cells[(6, 4, 3)] = 4
        glass = sub_chunk(-4, [storage(GROUND + [block('minecraft:glass')], cells)])
        k = key(1, 0, 0x2f, -4) + struct.pack('<Q', (1 << 40) << 8 | 1)
        with open(os.path.join(db_dir, '900000.ldb'), 'wb') as f:
            f.write(deflate_table([(k, glass)]))
        names = sorted(os.listdir(db_dir))
        assert any(n.endswith('.ldb') for n in names) and any(n.endswith('.log') for n in names), names
        with zipfile.ZipFile(out_path, 'w', zipfile.ZIP_DEFLATED) as z:
            z.writestr('levelname.txt', 'test')
            z.writestr('level.dat', b'\0' * 8)
            for n in names:
                if n.endswith(('.ldb', '.log')) or n.startswith(('CURRENT', 'MANIFEST')):
                    z.write(os.path.join(db_dir, n), 'db/' + n)
    finally:
        shutil.rmtree(tmp)


if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), 'data', 'bedrock_world.mcworld'))
