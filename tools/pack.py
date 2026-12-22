#!/usr/bin/env python3
"""Packs the built libraries: one .levipack per mod and game version (called by tools/build.sh).

  tools/pack.py <llvm-strip> <build dir> <out dir> <package>…     package: a game version ("1.26.66"), or "all"

  techki-<version>-mc<game>.levipack            TechKi
  techki-bot-<version>-mc<game>.levipack        TechKi 假人
  techki-itemflat-<version>-mc<game>.levipack   TechKi 平躺掉落物
  techki-<version>.levipack                     "all": TechKi with every game version in it, for the LeviMC listing
                                                (lip.toml can only name one file)

The library is compressed in independent 64 KiB pieces (ordinary deflate, flushed after each). TechKi's libraries for the
different game versions are the same apart from one block of data (GameData has a fixed size and no pointers), so nearly all
the pieces are the same bytes in every package, and git stores them once.
"""
import json
import os
import struct
import subprocess
import sys
import tempfile
import time
import zlib

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
MODS = [('techki', 'manifest.json'), ('techki-bot', 'bot/manifest.json'), ('techki-itemflat', 'itemflat/manifest.json')]


def deflate(data, piece=1 << 16):
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    out = [c.compress(data[i:i + piece]) + c.flush(zlib.Z_FULL_FLUSH) for i in range(0, len(data), piece)]
    return b''.join(out) + c.flush()


def write_zip(path, files):
    """files: [(ASCII name, bytes)]"""
    t = time.localtime()
    stamp = (t.tm_hour << 11 | t.tm_min << 5 | t.tm_sec // 2, (t.tm_year - 1980) << 9 | t.tm_mon << 5 | t.tm_mday)
    body, directory = b'', b''
    for name, data in files:
        packed = deflate(data)
        # version needed 2.0, no flags, method 8 (deflate), time and date, CRC, sizes, length of the name, no extra field
        head = struct.pack('<HHHHHIIIHH', 20, 0, 8, *stamp, zlib.crc32(data), len(packed), len(data), len(name), 0)
        # made by: 3 = Unix, so that the mode below (rw-r--r--) counts
        directory += (b'PK\x01\x02' + struct.pack('<H', 3 << 8 | 20) + head +
                      struct.pack('<HHHII', 0, 0, 0, 0o100644 << 16, len(body)) + name.encode('ascii'))
        body += b'PK\x03\x04' + head + name.encode('ascii') + packed
    end = b'PK\x05\x06' + struct.pack('<HHHHIIH', 0, 0, len(files), len(files), len(directory), len(body), 0)
    with open(path, 'wb') as f:
        f.write(body + directory + end)


def main():
    if len(sys.argv) < 5:
        sys.exit(__doc__)
    strip, build, out, packages = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
    os.makedirs(out, exist_ok=True)
    for package in packages:
        for name, manifest_path in MODS[:1] if package == 'all' else MODS:
            with open(os.path.join(ROOT, manifest_path), 'rb') as f:
                manifest = f.read()
            info = json.loads(manifest)
            with tempfile.TemporaryDirectory() as tmp:
                stripped = os.path.join(tmp, info['entry'])
                subprocess.run([strip, '--strip-unneeded', '-o', stripped,
                                os.path.join(build, 'packages', package, info['entry'])], check=True)
                with open(stripped, 'rb') as f:
                    lib = f.read()
            if info['version'].encode() + b'\0' not in lib:
                sys.exit(f'{manifest_path} says {info["version"]}, but the library does not: kVersion not changed?')
            suffix = '' if package == 'all' else '-mc' + package
            path = os.path.join(out, f'{name}-{info["version"]}{suffix}.levipack')
            write_zip(path, [('manifest.json', manifest), (info['entry'], lib)])
            print(f'Built {path} ({os.path.getsize(path) / 1024:.0f} KB)')


if __name__ == '__main__':
    main()
