#!/usr/bin/env python3
"""List or extract an RPG Maker archive (.rgssad / .rgss2a, version 1; .rgss3a, version 3).

Usage: nx2-rgssad.py <archive> [<outdir> [<substring>]]
Without outdir, lists the files. With a substring, extracts only names containing it
(case-insensitive). For checking a game you own before running it on the console:
the archive is only read, never changed.
"""
import os
import struct
import sys


def entries_v1(f):
    key = 0xDEADCAFE
    def adv(k):
        return (k * 7 + 3) & 0xFFFFFFFF
    while True:
        raw = f.read(4)
        if len(raw) < 4:
            return
        n = struct.unpack('<I', raw)[0] ^ key
        key = adv(key)
        name = bytearray(f.read(n))
        for i in range(n):
            name[i] ^= key & 0xFF
            key = adv(key)
        size = struct.unpack('<I', f.read(4))[0] ^ key
        key = adv(key)
        off = f.tell()
        yield name.decode('utf-8', 'replace'), off, size, key
        f.seek(off + size)


def entries_v3(f):
    key = (struct.unpack('<I', f.read(4))[0] * 9 + 3) & 0xFFFFFFFF
    while True:
        off, size, k, n = (x ^ key for x in struct.unpack('<4I', f.read(16)))
        if off == 0:
            return
        name = bytearray(f.read(n))
        kb = struct.pack('<I', key)
        for i in range(n):
            name[i] ^= kb[i % 4]
        yield name.decode('utf-8', 'replace'), off, size, k


def decrypt(data, key):
    out = bytearray(data)
    for i in range(0, len(out), 4):
        kb = struct.pack('<I', key)
        for j in range(min(4, len(out) - i)):
            out[i + j] ^= kb[j]
        key = (key * 7 + 3) & 0xFFFFFFFF
    return bytes(out)


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    arc = sys.argv[1]
    outdir = sys.argv[2] if len(sys.argv) > 2 else None
    sub = sys.argv[3].lower() if len(sys.argv) > 3 else None
    with open(arc, 'rb') as f:
        head = f.read(8)
        if head[:7] != b'RGSSAD\0':
            sys.exit('not an RGSS archive')
        ver = head[7]
        ents = list(entries_v1(f) if ver == 1 else entries_v3(f))
        for name, off, size, key in ents:
            name = name.replace('\\', '/')
            if outdir is None:
                print('%10d  %s' % (size, name))
                continue
            if sub and sub not in name.lower():
                continue
            f.seek(off)
            path = os.path.join(outdir, name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'wb') as o:
                o.write(decrypt(f.read(size), key))
    print('version %d, %d files' % (ver, len(ents)), file=sys.stderr)


main()
