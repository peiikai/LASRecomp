"""Sharp text above 1080p: tools/test_sharp_text.c, with the bundled fonts and without game files."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
FONTS = ROOT / 'third_party' / 'fonts'
with tempfile.TemporaryDirectory() as directory:
    exe = Path(directory) / ('sharp-text-test.exe' if os.name == 'nt' else 'sharp-text-test')
    subprocess.run(shlex.split(os.environ.get('CC', 'clang')) +
                   ['-std=gnu11', '-O1', '-Wall', '-Wno-unused-function', '-pthread', 'tools/test_sharp_text.c', '-lm', '-o', str(exe)],
                   cwd=ROOT, check=True)
    subprocess.run([str(exe), str(FONTS / 'DejaVu' / 'DejaVuSans.ttf'), str(FONTS / 'BIZUDPGothic' / 'BIZUDPGothic-Regular.ttf'),
                    str(FONTS / 'HyliaSerif' / 'HyliaSerifBeta-Regular.otf')], check=True, timeout=300)
