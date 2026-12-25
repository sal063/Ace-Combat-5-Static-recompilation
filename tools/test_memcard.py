"""Cuts a save off after each card call and looks at what is left on disk.

The game overwrites its save by deleting the file, creating it again, writing,
flushing, and closing (seen with PS2_TRACE_MC=1).  The same calls are run here
against the current ps2_memcard.c and against the one before the change, which
has to lose the save.  Also covers the session backup and finding the card from
another folder.

    python tools/test_memcard.py [card0.ps2mc]

A card given on the command line is copied and used in place of the made-up one.
Needs gcc and the git history.
"""
from pathlib import Path
import os
import shutil
import struct
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
out = root / 'out' / 'memcard_test'
out.mkdir(parents=True, exist_ok=True)
BEFORE = '625ac19'
DIR = '/BASLUS-20851AC5'
SAVE = DIR + '/BASLUS-20851AC5'
SIZE = 41104
EXE = '.exe' if os.name == 'nt' else ''


def build(name, source):
    exe = out / (name + EXE)
    subprocess.run(['gcc', '-std=gnu2x', '-O1', '-static', '-fno-strict-aliasing',
                    '-fwrapv', '-Wall', '-Wextra', '-Wno-unused-parameter',
                    '-I' + str(root / 'runtime/include'),
                    str(root / 'tools/memcard_test.c'), str(source),
                    '-o', str(exe)], check=True)
    return exe


def run(exe, calls, cwd=None, save_dir=None):
    env = dict(os.environ)
    env.pop('PS2_SAVE_DIR', None)
    if save_dir:
        env['PS2_SAVE_DIR'] = str(save_dir)
    r = subprocess.run([str(exe)], input=''.join(c + '\n' for c in calls),
                       cwd=cwd, env=env, capture_output=True, text=True, timeout=60)
    if r.returncode:
        raise SystemExit('harness failed: %s' % r.stderr)
    return [int(x) for x in r.stdout.split()]


def read_card(path):
    data = path.read_bytes()
    assert data[:8] == b'AC5MC01\0', 'not a card: %s' % path
    files, at = {}, 16
    for _ in range(struct.unpack_from('<I', data, 8)[0]):
        name = data[at:at + 256].split(b'\0')[0].decode()
        size = struct.unpack_from('<I', data, at + 256 + 16)[0]
        at += 320
        files[name] = data[at:at + size]
        at += size
    assert at == len(data), 'card length is wrong: %s' % path
    return files


def make_card(exe, folder):
    calls = ['mkdir ' + DIR]
    for name, size, byte in ((DIR + '/icon.sys', 964, 1), (SAVE, SIZE, 0xAA)):
        calls += ['open %s 515' % name, 'write 0 %d %d' % (size, byte), 'close 0']
    rc = run(exe, calls, save_dir=folder)
    assert min(rc) >= 0, rc


DELETE_AND_REWRITE = ['delete ' + SAVE, 'open %s 515' % SAVE,
                      'write 0 %d 187' % SIZE, 'flush 0', 'close 0']
# Harsher orders than the game's: a flush half way, and truncating in place.
IN_TWO_PIECES = ['delete ' + SAVE, 'open %s 515' % SAVE, 'write 0 1000 187',
                 'flush 0', 'write 0 %d 187' % (SIZE - 1000), 'close 0']
TRUNCATE = ['open %s 1539' % SAVE, 'flush 0', 'write 0 %d 187' % SIZE, 'close 0']


def cut_test(exe, start, calls):
    """Returns one of 'old', 'new', 'LOST', or 'PART' for each cut."""
    old = read_card(start)[SAVE]
    new = bytes([187]) * SIZE
    seen = []
    for cut in range(len(calls) + 1):
        with tempfile.TemporaryDirectory(dir=out) as folder:
            card = Path(folder) / 'card0.ps2mc'
            shutil.copyfile(start, card)
            rc = run(exe, calls[:cut], save_dir=folder)
            assert not rc or min(rc) >= 0, (calls[:cut], rc)
            data = read_card(card).get(SAVE)
            seen.append('old' if data == old else 'new' if data == new
                        else 'LOST' if data is None else 'PART')
            # What is left has to load.
            assert run(exe, ['info'], save_dir=folder)[0] in (0, -1)   # -1: newly seen
    return seen


def backup_test(exe, start):
    with tempfile.TemporaryDirectory(dir=out) as folder:
        card = Path(folder) / 'card0.ps2mc'
        bak = [Path(folder) / ('card0.ps2mc.bak%d' % i) for i in (1, 2, 3, 4)]
        shutil.copyfile(start, card)
        first = card.read_bytes()
        run(exe, ['info', 'delete ' + SAVE], save_dir=folder)
        assert not bak[0].exists() and card.read_bytes() == first, 'no change, no backup'
        twice = DELETE_AND_REWRITE + [c.replace(' 187', ' 204') for c in DELETE_AND_REWRITE]
        run(exe, twice, save_dir=folder)
        assert bak[0].read_bytes() == first, 'one backup, from before the first change'
        assert not bak[1].exists()
        history = [first]
        for byte in (1, 2, 3):
            history.append(card.read_bytes())
            run(exe, [c.replace(' 187', ' %d' % byte) for c in DELETE_AND_REWRITE],
                save_dir=folder)
        assert [b.read_bytes() for b in bak[:3]] == history[:0:-1]
        assert not bak[3].exists()
    print('backup: one per session that changes the card, the last three kept')


def folder_test(exe, start):
    with tempfile.TemporaryDirectory(dir=out) as top:
        tree = Path(top) / 'tree'
        program = tree / 'build' / 'gcc' / exe.name
        elsewhere = Path(top) / 'elsewhere'
        for d in (program.parent, elsewhere, tree / 'saves'):
            d.mkdir(parents=True)
        (tree / 'CMakeLists.txt').write_text('')
        shutil.copyfile(exe, program)
        shutil.copymode(exe, program)
        shutil.copyfile(start, tree / 'saves' / 'card0.ps2mc')

        # From another folder: the tree's card is used, none is made.
        assert run(program, ['open %s 1' % SAVE], cwd=elsewhere) == [0]
        assert not (elsewhere / 'saves').exists()
        # An empty card left there earlier does not hide the one with saves.
        (elsewhere / 'saves').mkdir()
        (elsewhere / 'saves' / 'card0.ps2mc').write_bytes(
            b'AC5MC01\0' + struct.pack('<II', 1, 1) + b'/'.ljust(256, b'\0')
            + bytes(20) + struct.pack('<H', 0x8027) + bytes(42))
        assert run(program, ['open %s 1' % SAVE], cwd=elsewhere) == [0]
        # A card with saves where the game was started still comes first.
        shutil.copyfile(start, elsewhere / 'saves' / 'card0.ps2mc')
        run(program, DELETE_AND_REWRITE, cwd=elsewhere)
        assert read_card(elsewhere / 'saves' / 'card0.ps2mc')[SAVE][:1] == bytes([187])
        assert (tree / 'saves' / 'card0.ps2mc').read_bytes() == start.read_bytes()
        # No card anywhere: the new one goes in the tree.
        shutil.rmtree(elsewhere / 'saves')
        shutil.rmtree(tree / 'saves')
        run(program, ['info'], cwd=elsewhere)
        assert (tree / 'saves' / 'card0.ps2mc').exists()
        assert not (elsewhere / 'saves').exists()
    print('folder: the existing card is found from another working directory')


def main():
    new_exe = build('new', root / 'runtime/src/ps2_memcard.c')
    before = out / 'memcard_before.c'
    before.write_bytes(subprocess.run(
        ['git', '-C', str(root), 'show', BEFORE + ':runtime/src/ps2_memcard.c'],
        check=True, capture_output=True).stdout)
    old_exe = build('before', before)

    with tempfile.TemporaryDirectory(dir=out) as folder:
        start = Path(folder) / 'card0.ps2mc'
        if len(sys.argv) > 1:
            shutil.copyfile(sys.argv[1], start)
        else:
            make_card(new_exe, folder)
        ok = True
        for label, calls in (('delete and rewrite', DELETE_AND_REWRITE),
                             ('in two pieces', IN_TWO_PIECES),
                             ('truncate', TRUNCATE)):
            was = cut_test(old_exe, start, calls)
            now = cut_test(new_exe, start, calls)
            print('%s, cut after 0..%d calls' % (label, len(calls)))
            print('  before:', ' '.join(was))
            print('  now:   ', ' '.join(now))
            ok &= 'LOST' in was or 'PART' in was
            ok &= set(now) == {'old', 'new'} and now[-1] == 'new'
        if not ok:
            raise SystemExit('memcard: FAILED')
        backup_test(new_exe, start)
        folder_test(new_exe, start)
    print('memcard: all checks passed')


main()
