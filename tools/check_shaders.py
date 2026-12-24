#!/usr/bin/env python3
"""Checks the vertex programs (port/source/*.v.pica) for what Azahar draws and a console's GPU hangs on:
an output register's component written twice, or an output register only partly written.

Reads straight through a program; a component written in both arms of a branch would be reported, so
write outputs outside of branches.
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NO_DEST = ('cmp', 'nop', 'end', 'emit', 'setemit', 'jmpc', 'jmpu', 'call', 'callc', 'callu', 'ifc', 'ifu',
           'for', 'break', 'breakc', 'mova')


def check(path):
    outs, written, bad = {}, {}, []
    for no, line in enumerate(open(path), 1):
        line = line.split(';')[0].strip()
        m = re.match(r'\.out\s+(\S+)\s+(\S+)', line)
        if m and m[1] != '-':
            outs[m[1]] = m[2]
            continue
        m = re.match(r'([a-z]\w*)\s+([A-Za-z_]\w*)(?:\.([xyzwrgbastpq]+))?\s*,', line)
        if not m or m[1] in NO_DEST or m[2] not in outs:
            continue
        for c in m[3] or 'xyzw':
            if c in written.setdefault(m[2], set()):
                bad.append('%s:%d: %s.%s is written a second time' % (path, no, m[2], c))
            written[m[2]].add(c)
    for name in outs:
        missing = ''.join(c for c in 'xyzw' if c not in written.get(name, ()))
        if missing:
            bad.append('%s: %s.%s is never written' % (path, name, missing))
    return bad


if __name__ == '__main__':
    files = sys.argv[1:] or sorted(glob.glob(os.path.join(ROOT, 'port/source/*.v.pica')))
    bad = [b for f in files for b in check(f)]
    print('\n'.join(bad) if bad else 'check_shaders: ok (%d programs)' % len(files))
    sys.exit(bool(bad))
