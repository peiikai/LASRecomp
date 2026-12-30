"""Mods list (runtime/mods.c): builds tools/test_mods.c with mods.c, the zip reader (miniz, as `make` fetches it) and
yyjson, and runs it in a scratch folder with the zips it imports. No game data."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parent.parent
MINIZ = ROOT / 'build' / 'miniz'
if not (MINIZ / '.fetched').exists():
    subprocess.run(['bash', 'tools/fetch_miniz.sh'], cwd=ROOT, check=True)
cc = shlex.split(os.environ.get('CC', 'clang'))
# (-pthread everywhere: mods.c locks with a pthread mutex; Windows' UCRT64 clang links winpthreads only when told)
extra = (['-D_FILE_OFFSET_BITS=64', '-D_POSIX_THREAD_SAFE_FUNCTIONS', '-DNOMINMAX'] if os.name == 'nt' else []) + ['-pthread']
# Windows 10 and Server 2022 take "CON.zip" and "aux.v2.zip" as the devices (Windows 11 doesn't; CON.zip "made"
# there is written to the console): those two imports are left out on Windows. The same renaming runs, and is
# checked, on macOS and Linux.
def device_names(scratch):
    return os.name == 'nt' or sys.platform in ('msys', 'cygwin')


def zips(scratch):
    with zipfile.ZipFile(scratch / 'good.zip', 'w') as z:
        z.writestr('Cool Mod/romfs/region_common/w.bin', 'w')
        z.writestr('Cool Mod/mod.json', '{"name": "Cool Mod"}')
        z.writestr('__MACOSX/._Cool Mod', '')
    # new versions of Cool Mod (the second with its folder in another case), and other mods with its folder's name
    for name, folder, files in [
            ('good2', 'Cool Mod', {'romfs/region_common/w2.bin': 'w2', 'mod.json': '{"name": "Cool Mod", "version": "2"}'}),
            ('good3', 'cool mod', {'romfs/region_common/w3.bin': 'w3', 'mod.json': '{"name": "Cool Mod", "version": "3"}'}),
            ('named', 'Cool Mod', {'romfs/region_common/w2.bin': 'n', 'mod.json': '{"name": "Another Mod"}'}),
            ('nofiles', 'Cool Mod', {'romfs/region_common/other.bin': 'n'}),
            ('noname', 'Cool Mod', {'mod.json': '{"version": "9"}'}),
            ('accent', 'Caf\u00e9', {'romfs/region_common/k.bin': 'new', 'mod.json': '{"name": "Accent"}'}),
            ('race', 'race', {'mod.json': '{"name": "Race"}', **{f'romfs/region_common/r{i}.bin': 'new' for i in range(60)}}),
            ('0100000000000000', '0100000000000000', {'romfs/region_common/w.bin': 'one'}),
            ('other', '0100000000000000', {'romfs/region_common/w.bin': 'two'}),
            ('badzip', 'Cool Mod', {'romfs/region_common/w2.bin': 'b', '../out.bin': 'no'})]:
        with zipfile.ZipFile(scratch / f'{name}.zip', 'w') as z:
            for f, text in files.items():
                z.writestr(f if f.startswith('..') else f'{folder}/{f}', text)
    with zipfile.ZipFile(scratch / 'flat.zip', 'w') as z:
        z.writestr('romfs/region_common/v.bin', 'v')
    with zipfile.ZipFile(scratch / 'empty.zip', 'w') as z:
        z.writestr('readme.txt', 'nothing')
    if not device_names(scratch):
        with zipfile.ZipFile(scratch / 'CON.zip', 'w') as z:
            z.writestr('romfs/region_common/c.bin', 'c')
        with zipfile.ZipFile(scratch / 'aux.v2.zip', 'w') as z:
            z.writestr('romfs/region_common/a.bin', 'a')
    with zipfile.ZipFile(scratch / 'mac.zip', 'w') as z:  # (a Mac zip: __MACOSX sorts before the real romfs)
        z.writestr('__MACOSX/romfs/region_common/._m.bin', '')
        z.writestr('atmosphere/contents/0100000000000000/romfs/region_common/m.bin', 'm')
    with zipfile.ZipFile(scratch / 'a very long mod name here.zip', 'w') as z:
        z.writestr('romfs/region_common/p.bin', 'p')
    with zipfile.ZipFile(scratch / 'order.txts.zip', 'w') as z:
        z.writestr('romfs/region_common/' + 'q' * 20, 'q')
    with zipfile.ZipFile(scratch / 'deep.zip', 'w') as z:
        z.writestr('romfs/' + 'd' * 120 + '/p.bin', 'p')
    # as long as Windows takes once it's in place (258 characters), longer while it's unpacked if that adds any
    name = 'n' * max(8, 258 - len(str(scratch)) - len('/mods/Long Path Mod/romfs/region_common/'))
    with zipfile.ZipFile(scratch / 'long.zip', 'w') as z:
        z.writestr('Long Path Mod/romfs/region_common/' + name, 'l')
    with zipfile.ZipFile(scratch / 'evil.zip', 'w') as z:
        z.writestr('romfs/region_common/ok.bin', 'ok')
        z.writestr('../escaped.bin', 'no')
    for i, name in enumerate(['romfs/region_common/NUL', 'romfs/COM1/x.bin', 'romfs/aux .txt',
                              'romfs\\region_common\\con.bin', 'romfs/nul.tar.gz', 'romfs/region_common/con.',
                              'romfs/com\u00b9.bin', 'romfs/COM0', 'romfs/conin$', 'romfs/lpt\u00b3/x.bin',
                              'romfs/prn.txt']):
        with zipfile.ZipFile(scratch / f'dev{i}.zip', 'w') as z:
            z.writestr('romfs/region_common/ok.bin', 'ok')
            z.writestr(name, 'no')
    with zipfile.ZipFile(scratch / 'order.txt.zip', 'w') as z:  # (the list's own file's name)
        z.writestr('romfs/region_common/o.bin', 'o')
    with zipfile.ZipFile(scratch / 'console.zip', 'w') as z:
        z.writestr('romfs/con_tent/console.bin', 'c')
    for i, name in enumerate(['C:drive.bin', '\\\\?\\C:\\long.bin', 'romfs/x.bin:stream']):
        with zipfile.ZipFile(scratch / f'drive{i}.zip', 'w') as z:
            z.writestr('romfs/region_common/ok.bin', 'ok')
            z.writestr(name, 'no')


# (zip import is on every platform: Android and iOS pick the zip through the system's picker)
for export in (1,):
    with tempfile.TemporaryDirectory() as directory:
        directory = Path(directory)
        exe = directory / ('test-mods.exe' if os.name == 'nt' else 'test-mods')
        srcs = ['runtime/mods.c', 'runtime/rando/json.c', 'tools/test_mods.c',
                f'-I{MINIZ}', 'runtime/zipfile.c', str(MINIZ / 'miniz.c')]
        if os.name == 'nt':  # the game's manifest (UTF-8 paths), as the app links it: the test makes non-ASCII folders
            (directory / 'manifest.rc').write_text('1 24 "windows.manifest"\n')
            subprocess.run(shlex.split(os.environ.get('WINDRES', 'windres')) +
                           ['-I', str(ROOT / 'runtime' / 'platform'), '-O', 'coff', str(directory / 'manifest.rc'),
                            '-o', str(directory / 'manifest.o')], cwd=ROOT, check=True)
            srcs += [str(directory / 'manifest.o')]
        subprocess.run(cc + ['-std=gnu11', '-Iruntime'] + srcs +
                       ['-o', str(exe)] + extra, cwd=ROOT, check=True)
        scratch = directory / 'scratch'
        scratch.mkdir()
        zips(scratch)
        env = dict(os.environ, LARECOMP_TEST_DEVICE_NAMES='1' if device_names(scratch) else '')
        run = subprocess.run([str(exe)], cwd=scratch, env=env, capture_output=True, text=True, encoding='utf-8', errors='replace')
        print(run.stdout, end='')
        if run.returncode:
            print(run.stderr, end='')
        assert run.returncode == 0 and 'all checks passed' in run.stdout, f'mods test failed (zip import {export})'
print('mods: order, overlaps, game versions, layouts, names and zip import work')
