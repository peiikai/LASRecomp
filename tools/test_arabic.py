"""Exercise the Arabic hooks with synthetic glyphs and the language pack with temporary files."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    cc = shlex.split(os.environ.get('CC', 'clang'))
    cxx = shlex.split(os.environ.get('CXX', 'clang++'))
    flags = ['-Wall', '-Werror', '-O2', '-Iruntime']
    pack = tmp / 'pack.o'
    subprocess.run([*cc, '-std=gnu11', *flags, '-c', 'runtime/language_pack.c', '-o', pack], cwd=root, check=True)
    for source, compiler, standard, objects in [('test_arabic.cpp', cxx, 'c++17', []),
                                                ('test_language_pack.c', cc, 'gnu11', [pack])]:
        exe = tmp / (source.split('.')[0] + ('.exe' if os.name == 'nt' else ''))
        subprocess.run([*compiler, '-std=' + standard, *flags, 'tools/' + source, *objects, '-o', exe], cwd=root, check=True)
        subprocess.run([exe], cwd=tmp, check=True, timeout=30)
