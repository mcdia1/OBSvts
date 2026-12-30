#!/usr/bin/env python3
"""Exercise the real PNG/GLES upload path with Mesa surfaceless EGL on Linux."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

here = Path(__file__).resolve().parent
obs = here.parents[2] / 'obs-studio'
flags = subprocess.check_output(['pkg-config', '--cflags', '--libs', 'Qt6Gui', 'egl', 'glesv2', 'libpng'], text=True)
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / 'test_gl'
    (Path(tmp) / 'obsconfig.h').touch()
    subprocess.run([
        os.environ.get('CXX', 'c++'), '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', '-fPIC',
        '-I', tmp, '-I', obs / 'libobs', '-I', obs / 'frontend/utility', here / 'test_gl.cpp',
        *shlex.split(flags), '-UNDEBUG', '-o', binary,
    ], check=True)
    subprocess.run([binary], check=True, env=dict(os.environ, EGL_PLATFORM='surfaceless', XDG_CACHE_HOME=tmp))
