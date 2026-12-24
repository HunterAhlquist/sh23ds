#!/usr/bin/env python3
"""Puts a pack's many small files into a few archives, pack/pak/*.pak.

  pak.py <pack> [--keep] [--only NAME[,NAME...]]
  pak.py <pack> --unpack

A console takes 0.2 ms per directory entry to open a file, up to 227 ms in the largest texture folder, and a
room reads 15 to 30 files; from an open archive each costs one read. port/source/pak.c reads them.

The files are moved in: an archive that exists already takes the loose files in place of its own ones of the
same name, so a converter run again needs only this script after it. --keep leaves the loose files where they
are (the app prefers the archives' copies). --unpack takes them all out again, for a converter that reads
another's output from the pack.

An archive is the files one after another, each from a multiple of 512; the index, one entry per file in the
order of its hash: u64 FNV-1a of the path in the pack in lower case, u32 offset, u32 size; and the foot:
"S3PK", u32 version (1), u32 files, u32 offset of the index. The names are beside it in <name>.lst, which the
app does not read. pak/list.txt names the archives the app opens; of a file in two, the later one's counts.
The browser packer writes the same format, but one archive after another in the order its workers finish
(site/packer/sinks.js PakSink).
"""
import os
import struct
import sys

ALIGN = 512
FOLDERS = ('chr', 'demo', 'events', 'map', 'pic', 'sheet')   # an archive each, and one for each area of bg


def groups(pack):
    out = {f: f for f in FOLDERS}
    out['floor'] = 'sound/floor'
    bg = os.path.join(pack, 'bg')
    for area in sorted(os.listdir(bg)) if os.path.isdir(bg) else []:
        if os.path.isdir(os.path.join(bg, area)) and not area.startswith('.'):
            out['bg_' + area] = 'bg/' + area
    return out


def wanted(rel):
    name = os.path.basename(rel)
    # rooms.txt keeps an area's folder there, which is how the app finds the areas (main.c list_areas)
    return not (name.startswith('.') or name.endswith('.json') or '/png/' in rel or
                (rel.startswith('bg/') and name == 'rooms.txt'))


def fnv(rel):
    h = 0xcbf29ce484222325
    for c in rel.lower().encode():
        h = (h ^ c) * 0x100000001b3 & 0xffffffffffffffff
    return h


def read_index(path):
    """{name: (offset, size)} of an archive and its list, {} without one"""
    lst = path[:-4] + '.lst'
    if not (os.path.exists(path) and os.path.exists(lst)):
        return {}
    with open(path, 'rb') as f:
        f.seek(-16, 2)
        end = f.tell()
        magic, version, count, index = struct.unpack('<4sIII', f.read(16))
        if magic != b'S3PK' or version != 1 or index + count * 16 != end:
            raise SystemExit('%s is damaged: remove it and convert its files again' % path)
        f.seek(index)
        at = {h: (o, n) for h, o, n in struct.iter_unpack('<QII', f.read(count * 16))}
    with open(lst) as f:
        return {n: at[fnv(n)] for n in f.read().splitlines()}


def build(pack, name, folder, keep=False):
    path = os.path.join(pack, 'pak', name + '.pak')
    old = read_index(path)
    loose = []
    for dirpath, dirnames, files in os.walk(os.path.join(pack, folder)):
        dirnames.sort()
        for fn in files:
            rel = os.path.relpath(os.path.join(dirpath, fn), pack).replace(os.sep, '/')
            if wanted(rel):
                loose.append(rel)
    if not loose:
        return len(old), 0
    names = sorted(set(old) | set(loose))
    hashes = {}
    for n in names:
        if hashes.setdefault(fnv(n), n) != n:
            raise SystemExit('two names with one hash: %s, %s' % (n, hashes[fnv(n)]))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fresh = set(loose)
    index = []
    src = open(path, 'rb') if old else None
    with open(path + '.new', 'wb') as out:
        for n in names:
            if n in fresh:
                with open(os.path.join(pack, n), 'rb') as f:
                    d = f.read()
            else:
                src.seek(old[n][0])
                d = src.read(old[n][1])
            out.write(b'\0' * (-out.tell() % ALIGN))
            index.append((fnv(n), out.tell(), len(d)))
            out.write(d)
        out.write(b'\0' * (-out.tell() % ALIGN))
        start = out.tell()
        for e in sorted(index):
            out.write(struct.pack('<QII', *e))
        out.write(struct.pack('<4sIII', b'S3PK', 1, len(index), start))
        if out.tell() >= 1 << 32:
            raise SystemExit('%s is over 4 GB' % path)
    if src:
        src.close()
    os.replace(path + '.new', path)
    with open(path[:-4] + '.lst', 'w', newline='\n') as f:
        f.write(''.join(n + '\n' for n in names))
    if not keep:
        for n in loose:
            os.remove(os.path.join(pack, n))
    return len(names), len(loose)


def fold(pack, keep=False, only=None):
    """The loose files into the archives; returns how many were moved."""
    have, moved = [], 0
    for name, folder in groups(pack).items():
        there = os.path.exists(os.path.join(pack, 'pak', name + '.pak'))
        n = new = 0
        if not only or name in only:
            n, new = build(pack, name, folder, keep)
        if n or there:
            have.append(name + '.pak')
        if new:
            print('pak/%s.pak: %d files, %d new' % (name, n, new), flush=True)
        moved += new
    if have:
        with open(os.path.join(pack, 'pak', 'list.txt'), 'w', newline='\n') as f:
            f.write(''.join(n + '\n' for n in have))
    return moved


def unpack(pack):
    """The archives' files back in their folders, and no archives (a converter that reads another's output)."""
    d = os.path.join(pack, 'pak')
    lst = os.path.join(d, 'list.txt')
    for pak in open(lst).read().split() if os.path.exists(lst) else []:
        path = os.path.join(d, pak)
        at = read_index(path)
        if not at:
            raise SystemExit('%s has no list of names (a browser pack): convert it again instead' % pak)
        with open(path, 'rb') as f:
            for n, (o, size) in at.items():
                to = os.path.join(pack, n)
                if os.path.exists(to):               # written since, so newer
                    continue
                os.makedirs(os.path.dirname(to), exist_ok=True)
                f.seek(o)
                with open(to, 'wb') as out:
                    out.write(f.read(size))
        os.remove(path)
        os.remove(path[:-4] + '.lst')
    if os.path.exists(lst):
        os.remove(lst)
        os.rmdir(d)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    only = None
    if '--only' in sys.argv:
        only = sys.argv[sys.argv.index('--only') + 1].split(',')
        args.remove(','.join(only))
    if len(args) != 1:
        sys.exit(__doc__)
    if '--unpack' in sys.argv:
        unpack(args[0])
    else:
        fold(args[0], '--keep' in sys.argv, only)


if __name__ == '__main__':
    main()
