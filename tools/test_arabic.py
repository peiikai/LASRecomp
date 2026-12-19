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
    for source, compiler, standard in [('test_arabic.cpp', cxx, 'c++17'), ('test_language_pack.c', cc, 'gnu11')]:
        exe = tmp / (source.split('.')[0] + ('.exe' if os.name == 'nt' else ''))
        subprocess.run([*compiler, '-std=' + standard, *flags, 'tools/' + source, pack, '-o', exe], cwd=root, check=True)
        if source == 'test_arabic.cpp':
            subprocess.run([exe, 'missing'], cwd=tmp, check=True, timeout=30)
            data = tmp / 'installed'
            messages = data / 'languages/ar/romfs/regionUS/USen/message'
            messages.mkdir(parents=True)
            (messages / 'System.msbt').write_bytes(b'fixture')
            (data / 'languages/ar/font.ttf').write_bytes(b'fixture')
        else:
            data = tmp
        subprocess.run([exe], cwd=data, check=True, timeout=30)
