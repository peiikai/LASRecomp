"""Exercise the Arabic hooks with synthetic glyphs and language packs with temporary files."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    cc = shlex.split(os.environ.get('CC', 'clang'))
    cxx = shlex.split(os.environ.get('CXX', 'clang++'))
    flags = ['-Wall', '-Werror', '-O2', '-Iruntime']
    objects = []
    for source in ['runtime/language_pack.c', 'runtime/arabic_pack.cpp', 'runtime/rando/fmt/msbt.cpp']:
        compiler, standard = (cxx, 'c++17') if source.endswith('.cpp') else (cc, 'gnu11')
        objects.append(tmp / (Path(source).stem + '.o'))
        subprocess.run([*compiler, '-std=' + standard, *flags, '-c', source, '-o', objects[-1]], cwd=root, check=True)
    for source, compiler, standard, uses in [('test_arabic.cpp', cxx, 'c++17', []),
                                             ('test_language_pack.c', cc, 'gnu11', objects[:1]),
                                             ('test_arabic_pack.cpp', cxx, 'c++17', objects)]:
        exe = tmp / (source.split('.')[0] + ('.exe' if os.name == 'nt' else ''))
        subprocess.run([*compiler, '-std=' + standard, *flags, 'tools/' + source, *uses, '-o', exe], cwd=root, check=True)
        data = tmp / (exe.stem + '-data')
        data.mkdir()
        if source == 'test_arabic_pack.cpp':
            (data / 'languages/ar/romfs/regionUS/USen/message').mkdir(parents=True)
        run = subprocess.run([exe], cwd=data, stderr=subprocess.PIPE, timeout=60)
        if run.returncode:  # (a pack that's turned down is logged: only of interest when a check fails)
            sys.exit(source + ' failed\n' + run.stderr.decode(errors='replace')[-4000:])
