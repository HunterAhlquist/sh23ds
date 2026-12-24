#!/usr/bin/env python3
"""Hands-free console tests: talks to the boot agent and to development builds over Wi-Fi.

  console.py install                 send the agent to the Homebrew Launcher's netloader (press Y there), once
  console.py info                    what is running, uptime, memory, battery
  console.py run [--sync]            send port/sh23ds-dev.3dsx and start it, with the console's own debug.txt
  console.py test <script ...>       run playtest scripts (tests/playtest/scripts names, or files), get the
                                     logs into .lr3ds/console/, exit 1 when one fails
        --sync                       send the changed pack files first
        --seconds N                  for a file without "pt" lines: let it run this long, then stop it
        --timeout N                  give up on a script after N seconds (900)
        --no-perf                    without the frame time log ("perflog 1")
        --draw                       draw every frame at the game's speed (leaves out "pt fast"), to measure it:
                                     tools/console/perfsum.py sums up the logs
  console.py sync [--dry-run]        send the pack files that differ (--pack DIR; the test SD card by default)
  console.py paks --pack DIR         the archives of DIR (tools/sh2conv/pak.py) built on the console from its own
                                     loose files and checked against DIR's: minutes, where sending them takes hours
        --delete                     also delete files the pack no longer has
        --big                        allow more than 300 MB
        --recheck                    read every file on the console again (after changing single files by hand)
  console.py get <path> [file] | put <file> <path> | ls <dir> | rm <path>     paths from the card's root
  console.py log                     the running game's log
  console.py crash                   the last crash.txt, with function names from the development build
  console.py exit | reboot           back to the agent; restart the console
  console.py fault <kind>            make the running program fail, to check that the console recovers: crash,
                                     thread (a crash outside the main thread), break or freeze
  console.py restore                 put the player's files back after a test that was cut off
  console.py uninstall               the Homebrew Launcher becomes /boot.3dsx again

Build first with tools/console/build.sh. The console's address is N3DS_IP, or the one of the last
install. The key both sides share is made by the install and kept in .lr3ds/console/devlink.key. Tests
move the player's saves and settings aside on the card and put them back; a copy also goes to
.lr3ds/console/player/. See port/TESTING.md, "Hands-free console tests".
"""
import argparse
import binascii
import fcntl
import hashlib
import hmac
import json
import os
import re
import secrets
import socket
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import netload  # noqa: E402

PORT = int(os.environ.get('N3DS_LINK_PORT', 17492))
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
BUILD = os.environ.get('N3DS_BUILD') or os.path.join(ROOT, 'port', 'sh23ds-dev.3dsx')   # N3DS_BUILD: another build
AGENT = os.path.join(ROOT, 'tools', 'console', 'agent', 'devagent.3dsx')
PACK = '/3ds/sh23ds'
APP = '/3ds/sh23ds-dev.3dsx'
KEPT = PACK + '/devlink-player'          # the player's files while a test runs
LOGS = ['ptlog.txt', 'perf.txt', 'stall.txt', 'crash.txt', 'mem.txt', 'sdbench.txt', 'stalllist.bin', 'enemylog.txt', 'textcheck.txt',
        'autotest.txt', 'autoperf_seen.txt']
BIG = 300 << 20


def data_root():
    """.lr3ds of this checkout, or the main checkout's when this is a worktree without one."""
    here = os.path.join(ROOT, '.lr3ds')
    if os.path.isdir(here):
        return here
    r = subprocess.run(['git', '-C', ROOT, 'rev-parse', '--path-format=absolute', '--git-common-dir'],
                       capture_output=True, text=True)
    main = os.path.join(os.path.dirname(r.stdout.strip()), '.lr3ds') if r.returncode == 0 else here
    return main if os.path.isdir(main) else here


DATA = data_root()
OUT = os.environ.get('N3DS_OUT') or os.path.join(DATA, 'console')     # N3DS_OUT: for trying this against an emulator
SD = os.path.join(DATA, 'save', 'Azahar', 'sdmc', '3ds', 'sh23ds')


class ConsoleError(Exception):
    pass


def say(text):
    print(text, flush=True)


def address():
    if os.environ.get('N3DS_IP'):
        return os.environ['N3DS_IP']
    try:
        with open(os.path.join(OUT, 'address')) as f:
            return f.read().strip()
    except OSError:
        raise SystemExit('set N3DS_IP to the console address (the agent shows it)')


def key():
    try:
        with open(os.path.join(OUT, 'devlink.key')) as f:
            return bytes.fromhex(f.read().strip())
    except OSError:
        raise SystemExit('no key yet: run console.py install')


class Link:
    """One connection. ok lines come back without the "ok", err lines as ConsoleError."""

    def __init__(self, timeout=5):
        self.s = socket.create_connection((address(), PORT), timeout=timeout)
        self.buf = b''                    # a program that is closing may still take the connection
        hello = self.line().split()
        if len(hello) != 3 or hello[:2] != ['SHLINK', '1']:
            raise ConsoleError('something else answers on port %d' % PORT)
        self.role = self.cmd('auth ' + hmac.new(key(), hello[2].encode(), hashlib.sha256).hexdigest())
        self.s.settimeout(90)

    def close(self):
        self.s.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def fill(self):
        got = self.s.recv(65536)
        if not got:
            raise ConnectionError('the console closed the connection')
        self.buf += got

    def line(self):
        while b'\n' not in self.buf:
            self.fill()
        out, self.buf = self.buf.split(b'\n', 1)
        return out.decode('utf-8', 'replace')

    def bytes(self, n):
        parts, have = [self.buf[:n]], min(n, len(self.buf))
        self.buf = self.buf[n:]
        while have < n:
            got = self.s.recv(min(n - have, 1 << 18))
            if not got:
                raise ConnectionError('the console closed the connection')
            parts.append(got)
            have += len(got)
        return b''.join(parts)

    def reply(self):
        text = self.line()
        if text.startswith('err'):
            raise ConsoleError(text[4:])
        return text[3:]

    def cmd(self, text):
        self.s.sendall(text.encode() + b'\n')
        return self.reply()

    def info(self):
        return dict(p.split('=', 1) for p in self.cmd('info').split())

    def files(self, command, path):
        """{path: size} for ls and tree, without the "._" files macOS leaves on a card."""
        self.s.sendall(('%s %s\n' % (command, path)).encode())
        out = {}
        while True:
            text = self.line()
            if text.startswith('f '):
                _, size, name = text.split(' ', 2)
                if not os.path.basename(name).startswith('._'):
                    out[name] = int(size)
            elif text.startswith('err'):
                raise ConsoleError(text[4:])
            else:
                return out

    def sum(self, path):
        size, mtime, crc = self.cmd('sum ' + path).split()
        return int(size), int(mtime), crc

    def crcs(self, paths, ahead=16):
        """The checksum of each file in turn; asks ahead, so that small files don't wait for the Wi-Fi."""
        paths = list(paths)
        for i in range(len(paths) + ahead):
            if i < len(paths):
                self.s.sendall(('crc %s\n' % paths[i]).encode())
            if 0 <= i - ahead < len(paths):
                yield self.reply().split()[2]

    def get(self, path, offset=0):
        return self.bytes(int(self.cmd('get %d %s' % (offset, path))))

    def put(self, path, data):
        """Sends a file, returns its time on the card."""
        self.cmd('put %d %08x %s' % (len(data), binascii.crc32(data), path))
        self.s.settimeout(90 + len(data) / 200e3)    # sendall's limit is for all of it, and an archive has 130 MB
        self.s.sendall(data)
        when = int(self.reply())
        self.s.settimeout(90)
        return when

    def remove(self, path):
        try:
            self.cmd('del ' + path)
        except ConsoleError:
            pass

    def log(self, offset):
        n, end = self.cmd('log %d' % offset).split()
        return self.bytes(int(n)).decode('utf-8', 'replace'), int(end)


LOST = (OSError, ConnectionError)


def wait_link(seconds, want=None, old=None):
    """The link once it answers: want is the role to wait for, old the id of a start that does not count
    any more. None when the time is up."""
    end = time.time() + seconds
    while time.time() < end:
        try:
            link = Link(timeout=3)
            if (want is None or link.role == want) and (old is None or link.info()['id'] != old):
                return link
            link.close()
        except LOST:
            pass
        time.sleep(1)
    return None


def to_agent():
    """The agent's link, ending the game when that is what runs."""
    link = wait_link(20)
    if not link:
        raise SystemExit('the console does not answer at %s (is the agent on its screen?)' % address())
    if link.role == 'agent':
        return link
    say('ending the running game')
    link.cmd('exit')
    link.close()
    link = wait_link(150, 'agent')       # a game that hangs on the way out is restarted after 20 s
    if not link:
        raise SystemExit('the game ended but the agent did not come back')
    return link


def lock():
    """One console: a second run from another checkout waits for the first."""
    os.makedirs(OUT, exist_ok=True)
    f = open(os.path.join(OUT, 'lock'), 'w')
    try:
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        say('another console.py is using the console; waiting for it')
        fcntl.flock(f, fcntl.LOCK_EX)
    return f


def read(path):
    with open(path, 'rb') as f:
        return f.read()


def load_json(path):
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def save_json(path, value):
    with open(path + '.new', 'w') as f:
        json.dump(value, f)
    os.replace(path + '.new', path)


# ---------------------------------------------------------------- the build and the pack

def send_app(link):
    if not os.path.exists(BUILD):
        raise SystemExit('no port/sh23ds-dev.3dsx: run tools/console/build.sh')
    data = read(BUILD)
    try:
        if link.sum(APP)[2] == '%08x' % binascii.crc32(data):
            say('the build is on the console already')
            return
    except ConsoleError:
        pass
    t = time.time()
    link.put(APP, data)
    say('sent the build, %d KB in %.1f s' % (len(data) >> 10, time.time() - t))


def pack_files(pack):
    """The files the pack's own list names, and the list itself."""
    try:
        with open(os.path.join(pack, 'files.txt')) as f:
            names = [n for n in f.read().split('\n') if n and not n.startswith('#')
                     and not n.rsplit('/', 1)[-1].startswith('.')]
    except OSError:
        raise SystemExit('no files.txt in %s: not a finished pack' % pack)
    missing = [n for n in names if not os.path.isfile(os.path.join(pack, n))]
    if missing:
        raise SystemExit('the pack misses %d of its files, such as %s' % (len(missing), missing[0]))
    return names + ['files.txt']


def local_sums(pack, names):
    cache_path = os.path.join(OUT, 'pack-sums.json')
    cache = load_json(cache_path)
    out = {}
    for n in names:
        p = os.path.join(pack, n)
        st = os.stat(p)
        c = cache.get(p)
        if not c or c[0] != st.st_size or c[1] != st.st_mtime_ns:
            cache[p] = c = [st.st_size, st.st_mtime_ns, '%08x' % binascii.crc32(read(p))]
        out[n] = (c[0], c[2])
    save_json(cache_path, cache)
    return out


def sync(link, pack, dry=False, delete=False, big=False, recheck=False):
    """Sends the pack files that differ. A file of another size differs; one of the same size is compared
    by checksum. The console's checksums are kept in console-sums.json and hold while the pack's list
    on the card (files.txt) has the same time stamp: a pack copied to the card brings a new one. Asking
    for every file's own time stamp takes minutes, since FAT looks each one up in its folder."""
    want = local_sums(pack, pack_files(pack))
    t = time.time()
    have = {p[len(PACK) + 1:]: size for p, size in link.files('tree', PACK).items()}
    say('the console has %d files (listed in %.0f s)' % (len(have), time.time() - t))
    cache_path = os.path.join(OUT, 'console-sums.json')
    cache = load_json(cache_path)
    stamp = list(link.sum(PACK + '/files.txt')) if 'files.txt' in have else None
    if recheck or not stamp or not stamp[1] or cache.get('stamp') != stamp:
        cache = {'stamp': stamp, 'sums': {}}
    sums = cache['sums']
    shown = [time.time()]

    def progress(i, n, done, since):
        if time.time() - shown[0] > 20:
            shown[0] = time.time()
            save_json(cache_path, cache)
            say('  %d of %d, %.2f MB/s' % (i, n, done / 1048576 / (time.time() - since)))

    try:
        unknown = [n for n in want if have.get(n) == want[n][0] and n not in sums]
        if unknown:
            say('checking %d files on the console (%d MB)' % (len(unknown), sum(want[n][0] for n in unknown) >> 20))
        t, done = time.time(), 0
        for i, (n, crc) in enumerate(zip(unknown, link.crcs(PACK + '/' + n for n in unknown))):
            sums[n] = crc
            done += want[n][0]
            progress(i + 1, len(unknown), done, t)
        send = [n for n in want if have.get(n) != want[n][0] or sums[n] != want[n][1]]
        size = sum(want[n][0] for n in send)
        dirs = {n.split('/')[0] for n in want if '/' in n}
        extra = [n for n in have if n not in want and '/' in n and n.split('/')[0] in dirs]
        say('%d files to send, %.1f MB; %d on the console that the pack does not have'
            % (len(send), size / 1048576, len(extra)))
        if dry:
            for mark, names in (('send', send), ('extra', extra)):
                for n in names[:40]:
                    say('  %-5s %s' % (mark, n))
                if len(names) > 40:
                    say('  %-5s ... and %d more' % (mark, len(names) - 40))
            return
        if size > BIG and not big:
            raise SystemExit('that is a lot for the Wi-Fi: copy the pack to the SD card instead, or add --big')
        # archives on the console only (console.py paks) would hide the newer loose files
        if send and 'pak/list.txt' in have and 'pak/list.txt' not in want:
            link.remove(PACK + '/pak/list.txt')
            say('the console\'s archives are older than this: off until the next "console.py paks"')
        # the list goes last: the game takes it for a finished copy
        t, done = time.time(), 0
        for i, n in enumerate(sorted(send, key=lambda n: n == 'files.txt')):
            data = read(os.path.join(pack, n))
            sums.pop(n, None)
            mtime = link.put(PACK + '/' + n, data)
            sums[n] = '%08x' % binascii.crc32(data)
            if n == 'files.txt':
                cache['stamp'] = [len(data), mtime, sums[n]]
            done += len(data)
            progress(i + 1, len(send), done, t)
        if send:
            say('sent %.1f MB in %.0f s' % (done / 1048576, time.time() - t))
        if delete:
            for n in extra:
                link.remove(PACK + '/' + n)
    finally:
        save_json(cache_path, cache)


def paks(link, pack):
    """The agent has no pak command (devlink.c), so the development build runs for it."""
    names = read(os.path.join(pack, 'pak', 'list.txt')).decode().split()
    before = link.info()['id']
    link.cmd('run ' + APP)
    link.close()
    link = wait_link(120, 'game', before)
    if not link:
        raise SystemExit('the game did not start')
    good = []
    for n in names:
        path = os.path.join(pack, 'pak', n)
        there = PACK + '/pak/' + n
        want = [os.path.getsize(path), '%08x' % binascii.crc32(read(path))]
        t = time.time()
        try:
            have = link.files('ls', PACK + '/pak')
        except ConsoleError:                 # no such folder yet
            have = {}
        if have.get(there) == want[0] and next(link.crcs([there])) == want[1]:
            say('%s is there' % n)
            good.append(n)
            continue
        link.put(there[:-4] + '.lst', read(path[:-4] + '.lst'))
        link.s.settimeout(1800)
        try:
            link.cmd('pak %d %s' % (want[0], there[:-4] + '.lst'))
            crc = next(link.crcs([there]))
        except ConsoleError as e:
            say('%s: %s' % (n, e))
            continue
        say('%s: %.1f MB in %.0f s, %s' % (n, want[0] / 1e6, time.time() - t, 'the same' if crc == want[1] else 'DIFFERENT'))
        if crc == want[1]:
            good.append(n)
        else:
            link.remove(there)
        link.put(PACK + '/pak/list.txt', ''.join(g + '\n' for g in good).encode())
    link.put(PACK + '/pak/list.txt', ''.join(g + '\n' for g in good).encode())
    link.cmd('exit')
    return 0 if len(good) == len(names) else 1


# ---------------------------------------------------------------- the player's files

def is_player_file(path):
    """Saves, settings and debug.txt: what the game or the player writes in the pack folder."""
    return re.fullmatch(r'(save\d*|clear)\.dat|(options|controls|debug)\.txt', os.path.basename(path)) is not None


def keep_player_files(link):
    """Copies them aside on the card, and here. The list goes last: with it the copies are whole."""
    restore_player_files(link)
    names = [p.rsplit('/', 1)[1] for p in link.files('ls', PACK) if is_player_file(p)]
    here = os.path.join(OUT, 'player', time.strftime('%Y%m%d-%H%M%S'))
    os.makedirs(here)
    for n in names:
        with open(os.path.join(here, n), 'wb') as f:
            f.write(link.get('%s/%s' % (PACK, n)))
        link.cmd('cp %s/%s\t%s/%s' % (PACK, n, KEPT, n))
    link.put(KEPT + '/list.txt', ''.join(n + '\n' for n in names).encode())


def restore_player_files(link):
    try:
        names = link.get(KEPT + '/list.txt').decode().split()
    except ConsoleError:
        return False
    for n in names:
        link.cmd('cp %s/%s\t%s/%s' % (KEPT, n, PACK, n))
    for p in link.files('ls', PACK):
        if is_player_file(p) and p.rsplit('/', 1)[1] not in names:
            link.remove(p)               # made by the test
    link.remove(KEPT + '/list.txt')
    for n in names:
        link.remove('%s/%s' % (KEPT, n))
    say("the player's saves and settings are back")
    return True


# ---------------------------------------------------------------- crashes

def symbolize(text):
    """Function names for crash.txt's addresses, from the development build's .elf."""
    elf = BUILD[:-5] + '.elf'
    where = re.search(r'^(?:crash|freeze)\S* .*?in the (\w+)', text, re.M)
    if where and where.group(1) == 'agent':
        elf = AGENT[:-5] + '.elf'
    anchor = re.search(r'^anchor devlink_start ([0-9a-f]+)', text, re.M)
    if not anchor or not os.path.exists(elf):
        return ''
    marks = []
    for name in ('pc', 'lr'):
        m = re.search(r'^%s ([0-9a-f]+)' % name, text, re.M)
        if m:
            marks.append((name, int(m.group(1), 16)))
    m = re.search(r'^stack ([0-9a-f ]+)', text, re.M)
    marks += [('stack', int(v, 16)) for v in m.group(1).split()] if m else []
    if not marks:
        return ''
    image = re.search(r'IMAGE=\$\{SH23DS_BUILD_IMAGE:-(\S+)\}', open(os.path.join(ROOT, 'port', 'build.sh')).read()).group(1)
    tool = ['docker', 'run', '--rm', '-i', '-v', os.path.dirname(elf) + ':/e:ro',
            os.environ.get('SH23DS_BUILD_IMAGE', image)]
    pre = '/opt/devkitpro/devkitARM/bin/arm-none-eabi-'
    name = '/e/' + os.path.basename(elf)
    r = subprocess.run(tool + [pre + 'nm', name], capture_output=True, text=True)
    base = re.search(r'^([0-9a-f]+) T devlink_start$', r.stdout, re.M)
    if not base:
        return ''
    shift = int(anchor.group(1), 16) - int(base.group(1), 16)
    # a return address is the instruction after the call
    at = [v - shift - (0 if n == 'pc' else 4) for n, v in marks]
    r = subprocess.run(tool + [pre + 'addr2line', '-f', '-s', '-e', name], capture_output=True, text=True,
                       input=''.join('%x\n' % a for a in at))
    lines = r.stdout.split('\n')
    return ''.join('%-6s %s  %s\n' % (n, lines[i * 2], lines[i * 2 + 1]) for i, (n, _) in enumerate(marks)
                   if i * 2 + 1 < len(lines))


# ---------------------------------------------------------------- tests

def script_path(name):
    for p in (name, os.path.join(ROOT, 'tests', 'playtest', 'scripts', name + '.pt'),
              os.path.join(DATA, 'playtest', 'scripts', name + '.pt')):
        if os.path.isfile(p):
            return p
    raise SystemExit('no script %s' % name)


def collect(link, out):
    """Gets what the run wrote and clears it off the card."""
    got = []
    for p in link.files('ls', PACK):
        n = p.rsplit('/', 1)[1]
        if n in LOGS or re.fullmatch(r'frame_\d+\w*\.(bmp|txt)', n):
            with open(os.path.join(out, n), 'wb') as f:
                f.write(link.get(p))
            link.remove(p)
            got.append(n)
    try:
        from PIL import Image
        for n in got:
            if n.endswith('.bmp'):       # the screen is stored on its side
                im = Image.open(os.path.join(out, n)).rotate(90, expand=True).transpose(Image.FLIP_LEFT_RIGHT)
                im.convert('RGB').save(os.path.join(out, n[:-4] + '.png'))
    except ImportError:
        pass
    return got


def run_test(link, name, args):
    """Runs one script; returns the agent's link and whether it passed."""
    path = script_path(name)
    name = os.path.splitext(os.path.basename(path))[0]
    lines = [l for l in read(path).decode().split('\n') if l.strip() and not l.startswith('#')]
    # the room sweep's measuring modes end by themselves too
    scripted = any(l.startswith('pt ') or re.match(r'autotest .* (perf|views|compare|steady)$', l) for l in lines)
    if not scripted and not args.seconds:
        raise SystemExit('%s has no "pt" lines, so it never ends by itself: add --seconds N' % name)
    if args.draw:
        lines = [l for l in lines if not l.startswith('pt fast')]
    if not args.no_perf and not any(l.startswith('perflog') for l in lines):
        lines.insert(0, 'perflog 1')
    if not any(l.startswith('logos') for l in lines):
        lines.insert(0, 'logos 0')
    for l in lines:
        m = re.match(r'pt load (\S+)', l)
        if m and m.group(1) not in args.made:
            save = os.path.join(SD, 'pt', m.group(1) + '.sav')
            if os.path.exists(save):
                link.put('%s/pt/%s.sav' % (PACK, m.group(1)), read(save))
    args.made |= {m.group(1) for l in lines for m in [re.match(r'pt save (\S+)', l)] if m}
    out = os.path.join(OUT, '%s-%s' % (time.strftime('%Y%m%d-%H%M%S'), name))
    os.makedirs(out)
    collect(link, out)                   # what an earlier run left
    for n in os.listdir(out):
        os.remove(os.path.join(out, n))
    link.put(PACK + '/debug.txt', ('\n'.join(lines) + '\n').encode())

    start = time.time()
    before = link.info()['id']
    link.cmd('run ' + APP)
    link.close()
    say('%s: started' % name)
    at, log, state, limit = 0, '', 'never started', args.seconds if not scripted else args.timeout
    link = wait_link(120, None, before)
    if link:
        state = 'stopped'                # a short script may be over before the first look
    if link and link.role == 'game':
        while True:
            try:
                text, at = link.log(at)
                log += text
                for l in text.split('\n'):
                    if ' FAIL ' in l or args.verbose and l:
                        say('  ' + l)
                if '# end of script' in log:
                    state = 'finished'
                    break
                if time.time() - start > limit:
                    state = 'time is up' if scripted else 'finished'
                    link.cmd('exit')
                    break
            except LOST:
                link.close()
                link = wait_link(150)    # the game is gone: the agent is next, after a restart perhaps
                if not link or link.role == 'agent':
                    break
                continue
            time.sleep(2)
        if link:
            link.close()
    link = wait_link(150, 'agent', before)
    if not link:
        raise SystemExit('%s: the console did not come back to the agent (%s)' % (name, state))
    took = time.time() - start
    got = collect(link, out)
    # the file is whole even when the link missed the last lines
    if 'ptlog.txt' in got:
        log = read(os.path.join(out, 'ptlog.txt')).decode('utf-8', 'replace')
        if state == 'stopped' and '# end of script' in log:
            state = 'finished'
    if state == 'stopped' and 'autotest.txt' in got and b'# done' in read(os.path.join(out, 'autotest.txt')):
        state = 'finished'
    passed, failed = log.count(' PASS '), log.count(' FAIL ')
    ok = state == 'finished' and not failed and 'crash.txt' not in got
    say('%s: %s, pass %d fail %d, %s (%.0f s)%s' % (name, 'ok' if ok else 'FAILED', passed, failed, state, took,
                                                  ', stalls logged' if 'stall.txt' in got else ''))
    if 'crash.txt' in got:
        crash = read(os.path.join(out, 'crash.txt')).decode('utf-8', 'replace')
        names = symbolize(crash)
        with open(os.path.join(out, 'crash.txt'), 'a') as f:
            f.write('\n' + names)
        say(crash + names)
    say('  logs in ' + os.path.relpath(out, os.path.dirname(DATA)))
    return link, ok


def test(args):
    for s in args.scripts:
        script_path(s)
    link = to_agent()
    good = True
    args.made = set()
    if args.sync:
        sync(link, args.pack)
    send_app(link)
    keep_player_files(link)
    try:
        for s in args.scripts:
            link, ok = run_test(link, s, args)
            good = good and ok
    finally:
        try:
            link.info()
        except (ConsoleError, *LOST):
            link = to_agent()
        restore_player_files(link)
    return 0 if good else 1


# ---------------------------------------------------------------- commands

def install():
    ip = os.environ.get('N3DS_IP') or address()
    if not os.path.exists(AGENT):
        raise SystemExit('no devagent.3dsx: run tools/console/build.sh')
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, 'devlink.key')
    if not os.path.exists(path):
        with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'w') as f:
            f.write(secrets.token_hex(32))
    with open(os.path.join(OUT, 'address'), 'w') as f:
        f.write(ip + '\n')
    link = wait_link(4)                  # an agent is there already: this is an update
    if link:
        if link.role != 'agent':
            link.close()
            link = to_agent()
        before = link.info()['id']
        link.put('/3ds/devagent.3dsx', read(AGENT))
        link.cmd('run /3ds/devagent.3dsx\tinstall')
        link.close()
        link = wait_link(60, 'agent', before)
    else:
        netload.send_file(ip, AGENT, ['install', key().hex()])
        link = wait_link(60, 'agent')
    if not link:
        raise SystemExit('the agent was sent but does not answer')
    say('the agent says: ' + link.log(0)[0].strip())


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                 usage=argparse.SUPPRESS)
    sub = ap.add_subparsers(dest='op', required=True)
    for name in ('install', 'uninstall', 'info', 'log', 'crash', 'exit', 'reboot', 'restore'):
        sub.add_parser(name)
    for name in ('run', 'test', 'sync', 'paks'):
        p = sub.add_parser(name)
        p.add_argument('--pack', default=SD)
        if name == 'test':
            p.add_argument('scripts', nargs='+')
            p.add_argument('--seconds', type=int, default=0)
            p.add_argument('--timeout', type=int, default=900)
            p.add_argument('--no-perf', action='store_true')
            p.add_argument('--draw', action='store_true')
            p.add_argument('--verbose', action='store_true')
        if name == 'sync':
            for flag in ('--dry-run', '--delete', '--big', '--recheck'):
                p.add_argument(flag, action='store_true')
        else:
            p.add_argument('--sync', action='store_true')
    p = sub.add_parser('get')
    p.add_argument('path')
    p.add_argument('file', nargs='?')
    p = sub.add_parser('put')
    p.add_argument('file')
    p.add_argument('path')
    for name in ('ls', 'rm'):
        sub.add_parser(name).add_argument('path')
    sub.add_parser('fault').add_argument('kind', choices=['crash', 'thread', 'break', 'freeze'])
    args = ap.parse_args()

    held = lock() if args.op not in ('info', 'log') else None    # noqa: F841  (kept until the end)
    if args.op == 'install':
        install()
    elif args.op == 'test':
        return test(args)
    elif args.op in ('run', 'sync', 'restore', 'uninstall', 'paks'):
        with to_agent() as link:
            restored = restore_player_files(link)
            if args.op == 'restore':
                if not restored:
                    say('nothing to put back')
            elif args.op == 'uninstall':
                before = link.info()['id']
                link.cmd('run /3ds/devagent.3dsx\tuninstall')
                again = wait_link(60, 'agent', before)
                say(again.log(0)[0].strip() if again else 'the agent did not answer again')
            elif args.op == 'paks':
                send_app(link)
                return paks(link, args.pack)
            elif args.op == 'sync':
                sync(link, args.pack, args.dry_run, args.delete, args.big, args.recheck)
            else:
                if args.sync:
                    sync(link, args.pack)
                send_app(link)
                link.cmd('run ' + APP)
                say('started')
    else:
        with Link() as link:
            if args.op == 'info':
                for k, v in link.info().items():
                    say('%-9s %s' % (k, v))
            elif args.op == 'log':
                sys.stdout.write(link.log(0)[0])
            elif args.op == 'crash':
                text = link.get(PACK + '/crash.txt').decode('utf-8', 'replace')
                say(text + symbolize(text))
            elif args.op in ('exit', 'reboot'):
                link.cmd(args.op)
            elif args.op == 'get':
                name = args.file or os.path.basename(args.path)
                with open(name, 'wb') as f:
                    f.write(link.get(args.path))
                say(name)
            elif args.op == 'put':
                link.put(args.path, read(args.file))
            elif args.op == 'fault':
                before = link.info()['id']
                link.cmd('fault ' + args.kind)
                t = time.time()
                again = wait_link(150, 'agent', before)
                if not again:
                    raise SystemExit('the console did not come back')
                text = again.get(PACK + '/crash.txt').decode('utf-8', 'replace')
                say('back in the agent after %.0f s\n%s' % (time.time() - t, text + symbolize(text)))
            elif args.op == 'rm':
                link.cmd('del ' + args.path)
            elif args.op == 'ls':
                for p, size in sorted(link.files('ls', args.path).items()):
                    say('%10d  %s' % (size, p))
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except ConsoleError as e:
        sys.exit('the console says: %s' % e)
    except LOST as e:
        sys.exit('no link to the console: %s' % e)
