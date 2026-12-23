#!/usr/bin/env python3
"""Writes the small Java edition structure files tests/Tests.cpp reads (tests/data/java_*)."""
import gzip
import struct
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / "tests" / "data"


class Double(float): pass
class Long(int): pass
class Short(int): pass
class Byte(int): pass
class IntList(list): pass
class LongArray(list): pass
class ByteArray(bytes): pass


def payload(v):
    if isinstance(v, Double): return 6, struct.pack(">d", v)
    if isinstance(v, Byte): return 1, struct.pack(">b", v)
    if isinstance(v, Short): return 2, struct.pack(">h", v)
    if isinstance(v, Long): return 4, struct.pack(">q", v)
    if isinstance(v, int): return 3, struct.pack(">i", v)
    if isinstance(v, ByteArray): return 7, struct.pack(">i", len(v)) + bytes(v)
    if isinstance(v, str):
        b = v.encode()
        return 8, struct.pack(">H", len(b)) + b
    if isinstance(v, IntList): return 9, b"\x03" + struct.pack(">i", len(v)) + b"".join(struct.pack(">i", x) for x in v)
    if isinstance(v, LongArray): return 12, struct.pack(">i", len(v)) + b"".join(struct.pack(">q", x) for x in v)
    if isinstance(v, list):
        if not v: return 9, b"\x00" + struct.pack(">i", 0)
        parts = [payload(x) for x in v]
        return 9, bytes([parts[0][0]]) + struct.pack(">i", len(v)) + b"".join(p for _, p in parts)
    if isinstance(v, dict):
        out = b""
        for k, x in v.items():
            t, p = payload(x)
            kb = k.encode()
            out += bytes([t]) + struct.pack(">H", len(kb)) + kb + p
        return 10, out + b"\x00"
    raise TypeError(type(v))


def write(name, root_name, root):
    t, p = payload(root)
    data = bytes([t]) + struct.pack(">H", len(root_name)) + root_name.encode() + p
    (OUT / name).write_bytes(gzip.compress(data, mtime=0))


def signed(v):
    return v - (1 << 64) if v >= 1 << 63 else v


def pack(values, bits):
    """Litematica's packing: values follow each other bit by bit and may cross into the next long."""
    total = (len(values) * bits + 63) // 64
    words = [0] * total
    for i, v in enumerate(values):
        bit = i * bits
        w, off = divmod(bit, 64)
        words[w] |= (v << off) & ((1 << 64) - 1)
        if off + bits > 64:
            words[w + 1] |= v >> (64 - off)
    return LongArray(signed(w) for w in words)


# 5 x 2 x 3: bottom layer stone; on top an oak stair facing east at (1,1,0), a waterlogged oak slab at (2,1,1),
# dirt at (1,1,1) (Litematica cell 21: its 3 bits cross into the second long), a block Bedrock does not have at
# (3,1,2) and glass at (4,1,2); the rest air.
SIZE = (5, 2, 3)
CELLS = {}
for x in range(5):
    for z in range(3):
        CELLS[(x, 0, z)] = "stone"
CELLS[(1, 1, 0)] = "stair"
CELLS[(2, 1, 1)] = "slab"
CELLS[(1, 1, 1)] = "dirt"
CELLS[(3, 1, 2)] = "modded"
CELLS[(4, 1, 2)] = "glass"
STATES = {
    "air": ("minecraft:air", {}),
    "stone": ("minecraft:stone", {}),
    "stair": ("minecraft:oak_stairs", {"facing": "east", "half": "bottom", "shape": "straight", "waterlogged": "false"}),
    "slab": ("minecraft:oak_slab", {"type": "bottom", "waterlogged": "true"}),
    "dirt": ("minecraft:dirt", {}),
    "modded": ("somemod:machine", {"facing": "north"}),
    "glass": ("minecraft:glass", {}),
}
ORDER = ["air", "stone", "stair", "slab", "dirt", "modded", "glass"]


def at(x, y, z):
    return CELLS.get((x, y, z), "air")


def palette_compounds():
    out = []
    for k in ORDER:
        name, props = STATES[k]
        c = {"Name": name}
        if props: c["Properties"] = dict(props)
        out.append(c)
    return out


def litematic():
    # One region given with a negative x size and a y offset, as Litematica writes when selecting backwards.
    sx, sy, sz = SIZE
    values = [ORDER.index(at(x, y, z)) for y in range(sy) for z in range(sz) for x in range(sx)]
    region = {
        "Position": {"x": 12, "y": 5, "z": 0},
        "Size": {"x": -sx, "y": sy, "z": sz},
        "BlockStatePalette": palette_compounds(),
        "BlockStates": pack(values, 3),
    }
    write("java_test.litematic", "", {"MinecraftDataVersion": 3700, "Version": 6, "Regions": {"main": region}})


def schem():
    sx, sy, sz = SIZE
    pal = {}
    for i, k in enumerate(ORDER):
        name, props = STATES[k]
        pal[name + ("[" + ",".join(f"{a}={b}" for a, b in sorted(props.items())) + "]" if props else "")] = i
    data = bytes(ORDER.index(at(x, y, z)) for y in range(sy) for z in range(sz) for x in range(sx))
    write("java_test.schem", "Schematic", {"Version": 2, "DataVersion": 3700, "Width": Short(sx), "Height": Short(sy),
                                           "Length": Short(sz), "Palette": pal, "PaletteMax": len(pal),
                                           "BlockData": ByteArray(data)})


def structure_nbt():
    blocks = [{"pos": IntList([x, y, z]), "state": ORDER.index(at(x, y, z))}
              for (x, y, z) in sorted(CELLS)]  # air cells left out: they stay as they are
    write("java_test.nbt", "", {"DataVersion": 3700, "size": IntList(list(SIZE)), "palette": palette_compounds(),
                                "blocks": blocks, "entities": []})


def old_schematic():
    """1.12 and before: 5 x 3 x 3, a number and a data value a cell, what is in chests by number or by name."""
    sx, sy, sz = 5, 3, 3
    cells = {(x, 0, z): (1, x) for x in range(sx) for z in range(sz)}  # stone, granite, ...
    cells |= {(0, 1, 0): (54, 2), (1, 1, 0): (54, 2),  # two chests that are one
              (3, 1, 0): (64, 1), (3, 2, 0): (64, 9),  # a door
              (0, 1, 2): (139, 0), (1, 1, 2): (139, 1), (1, 2, 2): (50, 5), (2, 1, 2): (85, 0),  # walls, a torch, a fence
              (4, 1, 0): (140, 0), (4, 1, 1): (144, 1), (4, 1, 2): (176, 6), (3, 1, 2): (26, 8), (3, 1, 1): (26, 0)}
    blocks, data = bytearray(sx * sy * sz), bytearray(sx * sy * sz)
    for (x, y, z), (block, value) in cells.items():
        blocks[(y * sz + z) * sx + x], data[(y * sz + z) * sx + x] = block, value
    tile = lambda x, y, z, name, more: {"id": name, "x": x, "y": y, "z": z} | more
    box = {"id": "minecraft:lime_shulker_box", "Slot": Byte(2), "Count": Byte(1), "Damage": Short(0), "tag": {"BlockEntityTag": {
        "Items": [{"id": "minecraft:stone", "Slot": Byte(0), "Count": Byte(64), "Damage": Short(5)}]}}}
    write("java_old.schematic", "Schematic", {
        "Width": Short(sx), "Height": Short(sy), "Length": Short(sz), "Materials": "Alpha",
        "Blocks": ByteArray(blocks), "Data": ByteArray(data),
        "TileEntities": [
            tile(0, 1, 0, "Chest", {"Items": [
                {"id": Short(276), "Slot": Byte(1), "Count": Byte(1), "Damage": Short(9),
                 "tag": {"ench": [{"id": Short(16), "lvl": Short(3)}]}},
                box]}),
            tile(4, 1, 0, "FlowerPot", {"Item": "minecraft:sapling", "Data": 2}),
            tile(4, 1, 1, "Skull", {"SkullType": Byte(3), "Rot": Byte(6)}),
            tile(4, 1, 2, "Banner", {"Base": 4, "Patterns": [{"Pattern": "mr", "Color": 1}]}),
            tile(3, 1, 2, "minecraft:bed", {"color": 13}), tile(3, 1, 1, "minecraft:bed", {"color": 13})],
        "Entities": [
            {"id": "ItemFrame", "Pos": [Double(2.5), Double(1.5), Double(1.03)], "Facing": Byte(0),
             "Item": {"id": Short(35), "Count": Byte(1), "Damage": Short(4)}},
            {"id": "MinecartRideable", "Pos": [Double(2.5), Double(2.1), Double(1.5)]}]})


def old_structure_nbt():
    """A structure block's file of 1.12.2: that version's names."""
    pal = [("chest", {"facing": "north"}), ("planks", {"variant": "birch"}), ("log", {"axis": "x", "variant": "jungle"}),
           ("lever", {"facing": "up_z", "powered": "true"}), ("stained_glass_pane", {"color": "silver", "north": "true"}),
           ("double_plant", {"facing": "north", "half": "lower", "variant": "syringa"}),
           ("double_plant", {"facing": "north", "half": "upper", "variant": "sunflower"})]
    at = {(0, 0, 0): 0, (1, 0, 0): 0, (2, 0, 0): 1, (3, 0, 0): 2, (3, 1, 0): 3, (0, 0, 1): 4, (1, 0, 1): 5, (1, 1, 1): 6}
    blocks = [{"pos": IntList(p), "state": i} for p, i in at.items()]
    blocks[0]["nbt"] = {"id": "minecraft:chest", "Items": [
        {"id": "minecraft:dye", "Slot": Byte(0), "Count": Byte(5), "Damage": Short(4)}]}
    write("java_old.nbt", "", {"DataVersion": 1343, "size": IntList([4, 2, 2]), "blocks": blocks, "entities": [],
                               "palette": [{"Name": "minecraft:" + n, "Properties": p} for n, p in pal]})


if __name__ == "__main__":
    litematic()
    schem()
    structure_nbt()
    old_schematic()
    old_structure_nbt()
