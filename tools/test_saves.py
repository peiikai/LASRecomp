"""Save bundles (runtime/saves.c): builds and runs tools/test_saves.c (export, inspect, import, backups, loose saves,
imports cut off at every working copy) in a scratch folder. Fetches miniz first if this checkout hasn't."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
plat = 'windows' if os.name == 'nt' else 'macos' if sys.platform == 'darwin' else 'linux'
flags = []
deps = os.environ.get('DEPS')  # (a prefix with SDL3, as for make DEPS=)
if deps:
    flags = [f'-I{deps}/include', f'-L{deps}/lib', f'-Wl,-rpath,{deps}/lib', '-lSDL3']
# MSYS2's pkgconf 3.0.11 installs pkg-config without .exe, which shutil.which can't find on Windows; pkgconf.exe stays
elif (pc := shutil.which('pkg-config') or shutil.which('pkgconf')) and subprocess.run([pc, '--exists', 'sdl3']).returncode == 0:
    flags = shlex.split(subprocess.run([pc, '--cflags', '--libs', 'sdl3'], capture_output=True, text=True,
                                       check=True).stdout)
elif sys.platform == 'darwin':
    brew = subprocess.run(['brew', '--prefix'], capture_output=True, text=True).stdout.strip() or '/opt/homebrew'
    flags = [f'-I{brew}/include', f'-L{brew}/lib', f'-Wl,-rpath,{brew}/lib', '-lSDL3']
extra = {'macos': [], 'linux': ['-pthread'],
         'windows': ['-D_FILE_OFFSET_BITS=64', '-DWIN32_LEAN_AND_MEAN', '-DNOMINMAX', '-pthread']}[plat]
# SAVES_TEST: the cut-off hook (never in the app); a small seed size cap, so the test needs no huge file
extra += ['-DSAVES_TEST', '-DMAX_SEED_BYTES=1048576']
if not (ROOT / 'build/miniz/.fetched').exists():
    subprocess.run(['bash', 'tools/fetch_miniz.sh'], cwd=ROOT, check=True)

with tempfile.TemporaryDirectory() as directory:
    exe = Path(directory).resolve() / ('test-saves.exe' if os.name == 'nt' else 'test-saves')
    subprocess.run(shlex.split(os.environ.get('CC', 'clang')) +
                   ['-O1', '-g', '-Iruntime', '-Ibuild/miniz', 'tools/test_saves.c', 'tools/test_saves_mount.c', 'runtime/saves.c',
                    'runtime/zipfile.c', 'build/miniz/miniz.c', '-o', str(exe)] + extra + flags, cwd=ROOT, check=True)
    sys.exit(subprocess.run([str(exe)], cwd=directory).returncode)
