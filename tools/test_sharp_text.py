"""Sharp text above 1080p: tools/test_sharp_text.c, with the bundled fonts and without game files."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
FONTS = ROOT / 'third_party' / 'fonts'
# Not on Windows: MSYS2's clang has no sanitizers in UCRT64. Without the last two checks, which stb_truetype itself fails
# on a damaged font: bytes shifted into the sign bit, and coordinates too large for their type.
SANITIZE = [] if os.name == 'nt' else ['-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                                       '-fno-sanitize=shift,float-cast-overflow']
with tempfile.TemporaryDirectory() as directory:
    exe = Path(directory) / ('sharp-text-test.exe' if os.name == 'nt' else 'sharp-text-test')
    subprocess.run(shlex.split(os.environ.get('CC', 'clang')) +
                   ['-std=gnu11', '-O1', '-Wall', '-Wno-unused-function', '-pthread', *SANITIZE, 'tools/test_sharp_text.c', '-lm', '-o', str(exe)],
                   cwd=ROOT, check=True)
    subprocess.run([str(exe), str(FONTS / 'DejaVu' / 'DejaVuSans.ttf'), str(FONTS / 'BIZUDPGothic' / 'BIZUDPGothic-Regular.ttf'),
                    str(FONTS / 'HyliaSerif' / 'HyliaSerifBeta-Regular.otf')], check=True, timeout=300)
