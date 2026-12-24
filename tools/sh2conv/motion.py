#!/usr/bin/env python3
"""One character motion the stage code sets by id, as an .s3a the port's chr.c plays.

  motion.py [--data DIR] [--exe FILE] [--out DIR]

The stages place some characters themselves (CharaCreate 0x48fcc0, then a motion setter such as
0x540cf0 with an id), outside any scene, from a file list of their own: the motion's record (id,
frames, speed, start, end, loop) is in a table, and the motions lie back to back in the .anm. Writes
pack/chr/<folder>/<name>.s3a with the frames from the motion's start to its end (S3A1, chr.py
convert_anm's layout).

  Maria lying in the day room S3 (stage 20, room 0x41, 0x58ef90): kind 0x106 (hhh Maria) with
  the file list 0x8db88c (data/demo/mar_hagureru/hhh_mar.anm) and motion 0xd49, which 0x540cf0 finds
  in the table at 0x6e7728 (ids from 3400; the motions lie back to back in the .anm) ->
  pack/chr/mar/hhh_mar_s3.s3a

The characters the stages and programs place in play (port/source/npc.c): the motion setters
(Angela 0x5407c0, Eddie 0x540650, Laura 0x540ab0, Maria 0x540cf0, Mary 0x53a990) start the record
at table + 12 * (id - first id), whose start and end are frames of the .anm in the file list the
placing code loaded, counted from its first frame (the play motions come first, the scene's after
them): Angela's 0xf3e is frames 64..155 of demo/haka_agl/agl.anm. Each is written as
pack/chr/<folder>/<name>.s3a; npc.c keeps the record's speed and loop.

Whole files, played by the port's own code:
  The boat on the lake (stage 38, character 0x10b, 0x53fe40): data/chr/boat/boat.anm, 474 frames.
  The motions 51, 52 and 53 (table 0x6e2298: both oars, the left, the right) are frames 0..149,
  150..299 and 300..449; 54, the boat lying at the pier, is 450..473 -> pack/chr/boat/boat.s3a
  James rowing: his motions 0x4e24..0x4e26 in the lake's table 0x8cf3d8 are 150 frames each at
  1044..1493 of his stage bank, which starts at 1024 (0x4e21, 20 frames, is 1024..1043): that bank
  is data/chr/jms/jms_stg_lake.anm, 470 frames of hll_jms' 41 bones, so the rowing is its frames
  20..469, three loops of 150 that 0x559e40 plays at the boat's own frame (0x5390d0 with the boat's
  0x5395e0) -> pack/chr/jms/jms_boat.s3a. jms_boat.anm (225 frames, three loops of 75) is not what
  the lake plays: rowed at half the boat's frame, its hands drifted off the oars.
"""
import argparse
import os
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ee  # noqa: E402
import sh2mdl  # noqa: E402
from demos import DEFAULT_DATA, DEFAULT_EXE, DEFAULT_OUT, anm_frames  # noqa: E402
from sound import Exe  # noqa: E402

# (motion id, record table, first id, model, anm, output folder, output name)
MOTIONS = [
    (0xd49, 0x6e7728, 3400, 'chr/mar/hhh_mar.mdl', 'demo/mar_hagureru/hhh_mar.anm', 'mar', 'hhh_mar_s3'),
]

# (motion id, record table, first id, model, anm of the placing code's file list, folder, name):
# the characters and their props npc.c places, frames start..end of the .anm counted from its first frame
NPC = [
    (0xf3d, 0x6e5c20, 0xf3c, 'chr/agl/agl.mdl', 'demo/haka_agl/agl.anm', 'agl', 'agl_f3d'),          # 0x59fd30
    (0xf3e, 0x6e5c20, 0xf3c, 'chr/agl/agl.mdl', 'demo/haka_agl/agl.anm', 'agl', 'agl_f3e'),          # 0x59fd30, 0x5a0740
    (0xf3f, 0x6e5c20, 0xf3c, 'chr/agl/agl.mdl', 'demo/papa_agl/agl.anm', 'agl', 'agl_f3f'),          # 0x580e30
    (0xf41, 0x6e5c20, 0xf3c, 'chr/agl/agl.mdl', 'demo/fire_agl/agl.anm', 'agl', 'agl_f41'),          # 0x575630
    (0x12c1, 0x6e4f58, 0x12c0, 'chr/edi/hhh_edi.mdl', 'demo/gero_edi/hhh_edi.anm', 'edi', 'edi_12c1'),     # 0x59d120
    (0x12c2, 0x6e4f58, 0x12c0, 'chr/edi/hhh_edi.mdl', 'demo/bp_edi_2/hhh_edi.anm', 'edi', 'edi_12c2'),     # 0x591dd0
    (0x12c3, 0x6e4f58, 0x12c0, 'chr/edi/hhh_edi.mdl', 'demo/killer_edi_e/hhh_edi.anm', 'edi', 'edi_12c3'), # 0x57f480
    (0xb55, 0x6e696c, 0xb54, 'chr/lau/lau.mdl', 'demo/hei_lau/lau.anm', 'lau', 'lau_b55'),            # 0x593d70
    (0xd4a, 0x6e7728, 0xd48, 'chr/mar/hhh_mar.mdl', 'demo/mar_ikiteruka/hhh_mar.anm', 'mar', 'hhh_mar_d4a'),  # 0x582750
    (0xd4b, 0x6e7728, 0xd48, 'chr/mar/hhh_mar.mdl', 'demo/mar_ikiteruka/hhh_mar.anm', 'mar', 'hhh_mar_d4b'),  # 0x582bd0
    (0xd4d, 0x6e7728, 0xd48, 'chr/mar/hhh_mar.mdl', 'demo/mar_deai/hhh_mar.anm', 'mar', 'hhh_mar_d4d'),       # 0x592830
    (0x282b, 0x6db230, 0x282a, 'chr/item/i_letter.mdl', 'demo/hei_lau/i_letter.anm', 'item', 'i_letter_282b'),  # 0x593d70
    (0x282d, 0x6db230, 0x282a, 'chr/item/b_piz.mdl', 'demo/bp_edi_2/b_piz.anm', 'item', 'b_piz_282d'),          # 0x591dd0
    (0xffb, 0x6d50cc, 0xffa, 'chr/mry/mry.mdl', 'demo/mry_yarinaoshi_a/mry.anm', 'mry', 'mry_ffb_48'),  # 0x440350
    (0xffc, 0x6d50cc, 0xffa, 'chr/mry/mry.mdl', 'demo/mar_isho_a/mry.anm', 'mry', 'mry_ffc_49'),        # 0x4410d0
    (0xffb, 0x6d50cc, 0xffa, 'chr/mry/mry.mdl', 'demo/jisatsu_a/mry.anm', 'mry', 'mry_ffb_50'),         # 0x43f500
    (0xffb, 0x6d50cc, 0xffa, 'chr/mry/mry.mdl', 'demo/fukatsu_a/mry.anm', 'mry', 'mry_ffb_51'),         # 0x574c80
]

# (model, anm, output folder, output name, first frame, frame count or None for the rest)
WHOLE = [
    ('chr/boat/boat.mdl', 'chr/boat/boat.anm', 'boat', 'boat', 0, None),
    ('chr/jms/hll_jms.mdl', 'chr/jms/jms_stg_lake.anm', 'jms', 'jms_boat', 20, 450),
]


def write_s3a(m, frames, path):
    out = [struct.pack('<4sIII', b'S3A1', 1, m.bone_count, len(frames))]
    for fr in frames:
        for e in fr:
            rot, trans = (e[0], e[1]) if e else (None, None)
            flags = (1 if rot is not None else 0) | (2 if trans is not None else 0)
            r = [int(round(x * 4096)) for x in rot] if rot is not None else [0, 0, 0]
            t = trans if trans is not None else (0.0, 0.0, 0.0)
            out.append(struct.pack('<3hH3f', *r, flags, *t))
    with open(path, 'wb') as f:
        f.write(b''.join(out))


def convert(exe, data, pack, anim, table, base, mdl, anm, folder, name):
    m = sh2mdl.load_mdl(os.path.join(data, mdl))
    d = ee.read(os.path.join(data, anm))
    roots = list(m.parents == 255)
    off, rec = 0, None
    for i in range(1, anim - base + 1):          # the motions before it, back to back from 0
        rec = struct.unpack('<6h', exe.read(table + 12 * i, 12))
        if rec[0] != base + i or rec[1] <= 0:
            print('%s: no motion record for %#x' % (name, base + i))
            return False
        offs = anm_frames(d, off, rec[1], m.bone_count, roots)
        if offs is None:
            print('%s: motion %#x runs off the end of %s' % (name, base + i, anm))
            return False
        if i < anim - base:
            off = offs[-1] + (offs[-1] & 1)
    # the motion's bytes on their own, decoded by sh2mdl from their first frame
    with tempfile.NamedTemporaryFile(suffix='.anm', delete=False) as t:
        t.write(d[offs[0]:offs[-1]])
    try:
        frames = sh2mdl.load_anm(t.name, m)
    finally:
        os.unlink(t.name)
    first, last = max(0, rec[3]), max(0, min(rec[4], len(frames) - 1))
    frames = frames[first:last + 1] or frames[:1]
    out = os.path.join(pack, 'chr', folder, name + '.s3a')
    os.makedirs(os.path.dirname(out), exist_ok=True)
    write_s3a(m, frames, out)
    print('%s: motion %#x, %d frames (loop %d) -> %s' % (name, anim, len(frames), rec[5], out))
    return True


def convert_abs(exe, data, pack, anim, table, base, mdl, anm, folder, name):
    m = sh2mdl.load_mdl(os.path.join(data, mdl))
    d = ee.read(os.path.join(data, anm))
    rec = struct.unpack('<6h', exe.read(table + 12 * (anim - base), 12))
    if rec[0] != anim or rec[1] <= 0 or rec[4] < rec[3]:
        print('%s: no motion record for %#x' % (name, anim))
        return False
    offs = anm_frames(d, 0, rec[4] + 1, m.bone_count, list(m.parents == 255))
    if offs is None:
        print('%s: motion %#x runs off the end of %s' % (name, anim, anm))
        return False
    with tempfile.NamedTemporaryFile(suffix='.anm', delete=False) as t:
        t.write(d[offs[0]:offs[-1]])
    try:
        frames = sh2mdl.load_anm(t.name, m)
    finally:
        os.unlink(t.name)
    frames = frames[rec[3]:rec[4] + 1]
    if len(frames) != rec[1]:
        print('%s: motion %#x has %d frames, the record %d' % (name, anim, len(frames), rec[1]))
        return False
    out = os.path.join(pack, 'chr', folder, name + '.s3a')
    os.makedirs(os.path.dirname(out), exist_ok=True)
    write_s3a(m, frames, out)
    print('%s: motion %#x, frames %d..%d of %s (speed %d, loop %d) -> %s' % (name, anim, rec[3], rec[4], anm, rec[2], rec[5], out))
    return True


def convert_whole(data, pack, mdl, anm, folder, name, first=0, count=None):
    m = sh2mdl.load_mdl(os.path.join(data, mdl))
    frames = sh2mdl.load_anm(os.path.join(data, anm), m)
    frames = frames[first:first + count] if count else frames[first:]
    out = os.path.join(pack, 'chr', folder, name + '.s3a')
    os.makedirs(os.path.dirname(out), exist_ok=True)
    write_s3a(m, frames, out)
    print('%s: %d frames -> %s' % (anm, len(frames), out))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--data', default=DEFAULT_DATA)
    ap.add_argument('--exe', default=DEFAULT_EXE)
    ap.add_argument('--out', default=DEFAULT_OUT)
    a = ap.parse_args()
    exe = Exe(a.exe)
    for anim, table, base, mdl, anm, folder, name in MOTIONS:
        convert(exe, a.data, a.out, anim, table, base, mdl, anm, folder, name)
    for anim, table, base, mdl, anm, folder, name in NPC:
        convert_abs(exe, a.data, a.out, anim, table, base, mdl, anm, folder, name)
    for mdl, anm, folder, name, first, count in WHOLE:
        convert_whole(a.data, a.out, mdl, anm, folder, name, first, count)


if __name__ == '__main__':
    main()
