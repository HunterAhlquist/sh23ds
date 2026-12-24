#!/usr/bin/env python3
"""Sums up what a console measured: perfsum.py <log folder ...> [--rooms N] [--slow N]

A folder of .lr3ds/console/ with perf.txt ("perflog 1", port/PERFORMANCE.md), autotest.txt ("autotest
warps ... views") or both. Prints the rooms with the longest GPU and CPU times, how many seconds held the
frame rate, and the slow frames with the part that took longest.
"""
import argparse
import collections
import os
import re
import sys

SEC = re.compile(r'^(\S+)\s+upd\s+([\d.]+) max\s+([\d.]+)\s+render.*?c3d cpu\s+([\d.]+) gpu\s+([\d.]+) max\s+([\d.]+)'
                 r'\s+frame max\s+([\d.]+)\s+lin (\d+).*?gaps (\d+)')
SLOW = re.compile(r'^(\S+)\s+slow frame (\d+): upd\s+([\d.]+) render\s+([\d.]+)(.*)')
VIEW = re.compile(r'^  perf (\S+) frames (\d+) max ([\d.]+) over17 (\d+) over33 (\d+) upd ([\d.]+) cpu ([\d.]+) work'
                  r' ([\d.]+) gpu ([\d.]+) gpumax ([\d.]+)(?: span ([\d.]+))? view (\d) (.*)')


def table(rows, head):
    rows = [head] + [[str(c) for c in r] for r in rows]
    wide = [max(len(r[i]) for r in rows) for i in range(len(head))]
    for r in rows:
        print('  ' + '  '.join(c.ljust(w) if i == 0 else c.rjust(w) for i, (c, w) in enumerate(zip(r, wide))))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('logs', nargs='+')
    ap.add_argument('--rooms', type=int, default=15)
    ap.add_argument('--slow', type=int, default=15)
    a = ap.parse_args()
    secs, slow, views = collections.defaultdict(list), [], collections.defaultdict(list)
    for d in a.logs:
        for name in ('perf.txt', 'autotest.txt'):
            p = os.path.join(d, name)
            if not os.path.exists(p):
                continue
            for line in open(p, errors='replace'):
                m = SEC.match(line)
                if m:
                    secs[m[1]].append([float(x) for x in m.groups()[1:]])
                    continue
                m = SLOW.match(line)
                if m:
                    parts = re.findall(r'(\S+) ([\d.]+)', m[5])
                    top = sorted(((float(t), n) for n, t in parts if n != 'r_wait'), reverse=True)[:3]
                    slow.append((float(m[3]) + float(m[4]), m[1], int(m[2]), ' '.join('%s %.1f' % (n, t) for t, n in top)))
                    continue
                m = VIEW.match(line)
                if m:
                    views[m[1]].append([float(x) for x in m.groups()[1:10]] + [float(m[11] or 0), m[13]])
    if views:
        n = sum(len(v) for v in views.values())
        over = [(max(x[8] for x in v), r, v) for r, v in views.items()]
        print('%d rooms, %d views; views whose GPU went over 16.7 ms: %d, over 12: %d; frames over 33 ms: %d'
              % (len(views), n, sum(x[8] > 16.7 for v in views.values() for x in v),
                 sum(x[8] > 12 for v in views.values() for x in v), sum(x[3] for v in views.values() for x in v)))
        table([[r, '%.1f' % g, '%.1f' % max(x[7] for x in v), '%.1f' % max(x[4] for x in v), '%.1f' % max(x[5] for x in v),
                '%.1f' % max(x[9] for x in v), '%.1f' % max(x[1] for x in v), int(sum(x[3] for x in v)), max(v, key=lambda x: x[8])[10]]
               for g, r, v in sorted(over, key=lambda o: -o[0])[:a.rooms]],
              ['room', 'gpu max', 'gpu avg', 'update', 'c3d cpu', 'span', 'frame max', 'over 33', 'step'])
    if secs:
        every = [x for v in secs.values() for x in v]
        good = sum(x[5] < 17.6 for x in every)
        print('%d seconds in %d rooms, %d (%.1f %%) without a late frame; sound gaps %d'
              % (len(every), len(secs), good, 100.0 * good / len(every), sum(x[7] for x in every)))
        table([[r, len(v), '%.1f' % max(x[4] for x in v), '%.1f' % (sum(x[3] for x in v) / len(v)),
                '%.1f' % (sum(x[0] for x in v) / len(v)), '%.1f' % (sum(x[2] for x in v) / len(v)),
                sum(x[5] >= 17.6 for x in v), '%d' % min(x[6] for x in v)]
               for r, v in sorted(secs.items(), key=lambda o: -max(x[4] for x in o[1]))[:a.rooms]],
              ['room', 'seconds', 'gpu max', 'gpu avg', 'update', 'c3d cpu', 'late s', 'linear KB'])
    if slow:
        print('%d slow frames; the longest:' % len(slow))
        table([['%.0f ms' % t, r, f, p] for t, r, f, p in sorted(slow, reverse=True)[:a.slow]], ['frame', 'room', 'number', 'longest parts'])
        by = collections.Counter(p.split(' ')[0] for _, _, _, p in slow if p)
        print('  longest part: ' + ', '.join('%s %d' % x for x in by.most_common(8)))
    if not (views or secs or slow):
        sys.exit('no measurements in ' + ' '.join(a.logs))


if __name__ == '__main__':
    main()
