#!/usr/bin/env python3
"""Runs playtest scripts side by side, each in its own emulator on its own throwaway SD card.

  tests/playtest/run.py chain            the critical path by teleport, the six endings, Born From a Wish
  tests/playtest/run.py walk boss        several suites at once
  tests/playtest/run.py w05 'b04*'       scripts by name or pattern
  tests/playtest/run.py --changed        the scripts that fit what git says changed (SUITES_FOR below)
  tests/playtest/run.py --fresh walk     each chapter waits for the one whose save it loads
  -j N      runs at a time (default: the Mac's performance cores)
  --list    print what would run and stop

A chapter starts from the save the chapter before it made (pt load / pt save). Those saves stay on the
main SD card from the last passing run, so by default every chapter starts at once from them and only
one whose save is missing waits for the script that makes it. --fresh makes all of them wait, which
plays the story through from New Game: use it after a change to the save layout, to what chapters hand
on (flags, items), or before a release. LR3DS_ARGS passes more options to lr3ds.

Each run gets .lr3ds/run/<name>/: links to the pack, its own saves, debug.txt and logs. It is removed
after a pass and kept after a failure. A passing chapter's saves go back to the main SD card; a boss
script's do not (b08 and b10 save under a chapter's name). Logs go to .lr3ds/playtest/logs/ as pt.sh's
do, the summary to run_summary.txt there. Exits 1 if anything failed.
"""
import argparse
import fnmatch
import os
import re
import shutil
import subprocess
import sys
import time
from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
SCRIPTS = os.path.join(ROOT, 'tests', 'playtest', 'scripts')
LR = os.path.join(ROOT, '.lr3ds')
BASE = os.environ.get('LR3DS_SAVE', os.path.join(LR, 'save'))
SDPATH = os.path.join('Azahar', 'sdmc', '3ds', 'sh23ds')
LOGS = os.path.join(LR, 'playtest', 'logs')
CORE = os.environ.get('AZAHAR_CORE', os.path.expanduser(
    '~/Developer/tools/azahar/azahar-libretro-macos-arm64-2126.2/azahar_libretro.dylib'))
APP = os.environ.get('APP', os.path.join(ROOT, 'port', 'sh23ds.3dsx'))
MODEL = os.environ.get('LR3DS_MODEL', 'New 3DS')

SUITES = {
    'chain': ['c*', 'e_*'],
    'walk': ['w*'],
    'boss': ['b02', 'b04g', 'b07g', 'b08g', 'b10g', 'bmaryg', 'b04', 'b07', 'b08', 'bmary'],
    'bossgod': ['b02', 'b*g'],
    'endings': ['e_*'],
}
SUITES['all'] = SUITES['chain'] + SUITES['walk'] + SUITES['boss']

# --changed: the first pattern a changed file fits picks its scripts; the chain is always in
SUITES_FOR = [
    (r'port/source/(enemy|combat|mist|blood|chrlight)\.', ['bossgod', 'walk']),
    (r'port/source/(collide|playnav|stagewalls|move|tpcam|camray)\.|port/source/game/view/', ['walk']),
    (r'port/source/(main|playtest|events|maria|boat)\.', ['walk']),
    (r'port/source/', []),
    (r'tests/playtest/scripts/(\w+)\.pt', ['\\1']),
]
FATAL = re.compile(r'unmapped [A-Za-z0-9]* @ 0x[0-9A-Fa-f]* at PC 0x[0-9A-Fa-f]*|broke execution.*')


class Job:
    def __init__(self, name):
        self.name = name
        self.lines = [l for l in open(os.path.join(SCRIPTS, name + '.pt')).read().splitlines()
                      if not l.startswith('#')]
        text = '\n'.join(self.lines)
        self.saves = re.findall(r'^pt save (\S+)', text, re.M)
        self.loads = [s for s in re.findall(r'^pt load (\S+)', text, re.M) if s not in self.saves]
        self.keeps = name[0] in 'cw'        # chapters own their saves
        # a fight without god mode asks whether it can be won, and the driver is no great player: any win will do
        self.tries = 5 if name[0] == 'b' and re.search(r'^pt god 0', text, re.M) else 1


def perf_cores():
    try:
        return int(subprocess.run(['sysctl', '-n', 'hw.perflevel0.physicalcpu'], capture_output=True, text=True).stdout)
    except ValueError:
        return max(2, (os.cpu_count() or 4) // 2)


def changed_wants():
    git = lambda *a: subprocess.run(['git', '-C', ROOT] + list(a), capture_output=True, text=True).stdout.split('\n')
    base = git('merge-base', 'HEAD', 'main')[0] or 'HEAD'
    files = [f for f in git('diff', '--name-only', base) + git('ls-files', '-o', '--exclude-standard') if f]
    want = []
    for f in files:
        for pat, names in SUITES_FOR:
            m = re.match(pat, f)
            if m:
                want += ['chain'] + [m.expand(n) for n in names]
                break
    return list(dict.fromkeys(want))


def pick(wants):
    have = sorted(f[:-3] for f in os.listdir(SCRIPTS) if f.endswith('.pt'))
    out = []
    for w in wants:
        for pat in SUITES.get(w, [w]):
            hit = [n for n in have if fnmatch.fnmatch(n, pat)]
            if not hit:
                sys.exit('no script or suite named ' + pat)
            out += hit
    return [Job(n) for n in dict.fromkeys(out)]


def make_sd(job):
    """The run's own SD card: the pack's folders linked, everything the game writes copied."""
    run = os.path.join(LR, 'run', job.name)
    shutil.rmtree(run, ignore_errors=True)
    sd = os.path.join(run, 'save', SDPATH)
    src = os.path.join(BASE, SDPATH)
    os.makedirs(os.path.join(sd, 'pt'))
    os.makedirs(os.path.join(run, 'sys'))
    shutil.copy(os.path.join(src, '..', 'dspfirm.cdc'), os.path.join(sd, '..'))
    for e in os.scandir(src):
        if e.is_dir():
            if e.name != 'pt':
                os.symlink(os.path.realpath(e.path), os.path.join(sd, e.name))
        elif not re.match(r'(frame_|debug\.txt|ptlog|perf|stall|autotest|autoperf)', e.name):
            shutil.copy(e.path, sd)
    for s in job.loads:
        shutil.copy(os.path.join(src, 'pt', s + '.sav'), os.path.join(sd, 'pt'))
    open(os.path.join(sd, 'debug.txt'), 'w').write('\n'.join(job.lines) + '\n')
    return run, sd


def play(job, frames, limit):
    start = time.time()
    run, sd = make_sd(job)
    out = os.path.join(LOGS, job.name + '.lr3ds')
    cmd = [os.path.join(ROOT, 'tools', 'lr3ds', 'lr3ds'), CORE, APP, '--save', os.path.join(run, 'save'),
           '--sys', os.path.join(run, 'sys'), '--opt', 'citra_graphics_api=Software',
           '--opt', 'citra_is_new_3ds=' + MODEL, '--frames', str(frames),
           '--stop-on', os.path.join(sd, 'ptlog.txt') + ':# end of script'] + os.environ.get('LR3DS_ARGS', '').split()
    why = ''
    with open(out, 'w') as f:
        try:
            subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, timeout=limit)
        except subprocess.TimeoutExpired:
            why = ', stopped after %d s' % limit
    log = ''
    if os.path.exists(os.path.join(sd, 'ptlog.txt')):
        shutil.copy(os.path.join(sd, 'ptlog.txt'), os.path.join(LOGS, job.name + '.log'))
        log = open(os.path.join(LOGS, job.name + '.log'), errors='replace').read()
    emu = open(out, errors='replace').read()
    ok, bad, done = log.count(' PASS '), log.count(' FAIL '), log.count('# end of script')
    fatal = FATAL.search(emu)
    n = re.search(r'^\[done\] (\d+) frames', emu, re.M)
    passed = not bad and done and not fatal and not why
    if passed and job.keeps:
        os.makedirs(os.path.join(BASE, SDPATH, 'pt'), exist_ok=True)
        for s in job.saves:
            made = os.path.join(sd, 'pt', s + '.sav')
            if os.path.exists(made):        # a rename, so a run reading the save never sees half of it
                tmp = os.path.join(BASE, SDPATH, 'pt', '.%s.%s' % (s, job.name))
                shutil.copy(made, tmp)
                os.replace(tmp, os.path.join(BASE, SDPATH, 'pt', s + '.sav'))
    if passed:
        shutil.rmtree(run, ignore_errors=True)
    return passed, '%s: pass %d fail %d finished %d (%d s, %s frames)%s%s' % (
        job.name, ok, bad, done, time.time() - start, n.group(1) if n else '?', why,
        ', a console stops here: ' + fatal.group(0) if fatal else '')


def play_tries(job, frames, limit):
    for n in range(1, job.tries + 1):
        passed, line = play(job, frames, limit)
        if passed or n == job.tries:
            return passed, line + (', try %d of %d' % (n, job.tries) if job.tries > 1 else '')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('names', nargs='*')
    ap.add_argument('-j', type=int, default=perf_cores())
    ap.add_argument('--fresh', action='store_true')
    ap.add_argument('--changed', action='store_true')
    ap.add_argument('--list', action='store_true')
    ap.add_argument('--frames', type=int, default=400000)
    ap.add_argument('--timeout', type=int, default=3000)
    a = ap.parse_args()
    wants = a.names + (changed_wants() if a.changed else [])
    if not wants:
        if a.changed:
            print('no game code or script changed')
            return 0
        ap.error('name a suite (%s) or scripts' % ', '.join(SUITES))
    jobs = pick(wants)

    # who makes each save; a script waits for it when the save is missing, or always with --fresh
    maker = {s: j for j in jobs if j.keeps for s in j.saves}
    missing = lambda s: not os.path.exists(os.path.join(BASE, SDPATH, 'pt', s + '.sav'))
    need = {}
    for j in jobs:
        for s in j.loads:
            if missing(s) and s not in maker:
                sys.exit('%s loads %s.sav, which is missing: run the chapter that saves it too' % (j.name, s))
        need[j] = {maker[s] for s in j.loads if s in maker and (a.fresh or missing(s))}
    for j in jobs:
        if a.list:
            print(j.name + (' after ' + ', '.join(sorted(d.name for d in need[j])) if need[j] else ''))
    if a.list:
        return 0
    for p, what in ((CORE, 'the Azahar core (AZAHAR_CORE)'), (APP, 'the build (port/build.sh)'),
                    (os.path.join(BASE, SDPATH, 'bg'), 'the pack on the virtual SD')):
        if not os.path.exists(p):
            sys.exit('missing %s: %s' % (what, p))
    os.makedirs(LOGS, exist_ok=True)

    start, done, lines = time.time(), {}, []
    waiting, running = list(jobs), {}
    with ThreadPoolExecutor(a.j) as pool:
        while waiting or running:
            for j in list(waiting):
                if any(done.get(d) is False for d in need[j]):
                    waiting.remove(j)
                    done[j] = False
                    lines.append('%s: not run, the chapter before it failed' % j.name)
                    print(lines[-1], flush=True)
                elif all(d in done for d in need[j]):
                    waiting.remove(j)
                    running[pool.submit(play_tries, j, a.frames, a.timeout)] = j
            for f in wait(running, return_when=FIRST_COMPLETED).done if running else ():
                j = running.pop(f)
                done[j], line = f.result()
                lines.append(line)
                print(('ok    ' if done[j] else 'FAIL  ') + line, flush=True)
    failed = [j.name for j in jobs if not done[j]]
    lines.append('%d of %d passed in %d s%s' % (len(jobs) - len(failed), len(jobs), time.time() - start,
                                               ', failed: ' + ' '.join(failed) if failed else ''))
    print(lines[-1])
    open(os.path.join(LOGS, 'run_summary.txt'), 'w').write('\n'.join(lines) + '\n')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
