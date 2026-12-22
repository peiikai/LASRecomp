"""Exercise the Arabic text hooks with synthetic glyphs."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
cxx = shlex.split(os.environ.get('CXX', 'clang++'))
with tempfile.TemporaryDirectory() as directory:
    exe = Path(directory) / ('test_arabic.exe' if os.name == 'nt' else 'test_arabic')
    subprocess.run([*cxx, '-std=c++17', '-Wall', '-Werror', '-O2', '-Iruntime', 'tools/test_arabic.cpp', '-o', exe],
                   cwd=root, check=True)
    subprocess.run([exe], check=True, timeout=60)
