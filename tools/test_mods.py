"""Mods list (runtime/mods.c): builds tools/test_mods.c with mods.c, the zip reader (miniz, as `make` fetches it) and
yyjson, and runs it in a scratch folder with the zips it imports. No game data."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parent.parent
MINIZ = ROOT / 'build' / 'miniz'
if not (MINIZ / '.fetched').exists():
    subprocess.run(['bash', 'tools/fetch_miniz.sh'], cwd=ROOT, check=True)
cc = shlex.split(os.environ.get('CC', 'clang'))
extra = ['-D_FILE_OFFSET_BITS=64', '-D_POSIX_THREAD_SAFE_FUNCTIONS', '-DNOMINMAX'] \
    if os.name == 'nt' else []
with tempfile.TemporaryDirectory() as directory:
    directory = Path(directory)
    exe = directory / ('test-mods.exe' if os.name == 'nt' else 'test-mods')
    subprocess.run(cc + ['-std=gnu11', '-DLARECOMP_IOSEXPORT=1', '-Iruntime', f'-I{MINIZ}', 'runtime/mods.c',
                         'runtime/zipfile.c', str(MINIZ / 'miniz.c'), 'runtime/rando/json.c', 'tools/test_mods.c',
                         '-o', str(exe)] + extra, cwd=ROOT, check=True)
    scratch = directory / 'scratch'
    scratch.mkdir()
    with zipfile.ZipFile(scratch / 'good.zip', 'w') as z:
        z.writestr('Cool Mod/romfs/region_common/w.bin', 'w')
        z.writestr('Cool Mod/mod.json', '{"name": "Cool Mod"}')
        z.writestr('__MACOSX/._Cool Mod', '')
    with zipfile.ZipFile(scratch / 'flat.zip', 'w') as z:
        z.writestr('romfs/region_common/v.bin', 'v')
    with zipfile.ZipFile(scratch / 'empty.zip', 'w') as z:
        z.writestr('readme.txt', 'nothing')
    with zipfile.ZipFile(scratch / 'evil.zip', 'w') as z:
        z.writestr('romfs/region_common/ok.bin', 'ok')
        z.writestr('../escaped.bin', 'no')
    for i, name in enumerate(['C:drive.bin', '\\\\?\\C:\\long.bin', 'romfs/x.bin:stream']):
        with zipfile.ZipFile(scratch / f'drive{i}.zip', 'w') as z:
            z.writestr('romfs/region_common/ok.bin', 'ok')
            z.writestr(name, 'no')
    run = subprocess.run([str(exe)], cwd=scratch, capture_output=True, text=True)
    print(run.stdout, end='')
    if run.returncode:
        print(run.stderr, end='')
    assert run.returncode == 0 and 'all checks passed' in run.stdout, 'mods test failed'
    print('mods: order, overlaps, game versions, layouts and zip import work')
