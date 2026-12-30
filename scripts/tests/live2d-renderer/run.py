#!/usr/bin/env python3
"""Host test for transparent source transitions using libobs headers and a fake graphics device."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

here = Path(__file__).resolve().parent
obs = here.parents[2] / 'obs-studio'
utility = obs / 'frontend/utility'
flags = subprocess.check_output(['pkg-config', '--cflags', '--libs', 'Qt6Widgets', 'Qt6Concurrent'], text=True)
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / 'obsconfig.h').touch()
    common = [os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall', '-Wextra', '-Werror', '-fPIC',
              '-I', tmp, '-I', obs / 'libobs', '-I', obs / 'frontend', '-I', obs / 'frontend/api', '-I', utility]
    targets = {
        'test_renderer': [],
        'test_picker': [utility / 'Live2DModels.cpp', obs / 'frontend/settings/Live2DSettings.cpp'],
    }
    for name, extra in targets.items():
        binary = Path(tmp) / name
        subprocess.run([*common, here / f'{name}.cpp', here / 'properties.cpp', utility / 'Live2DRenderer.cpp', *extra,
                        *shlex.split(flags), '-UNDEBUG', '-o', binary], check=True)
        subprocess.run([binary], check=True, env=dict(os.environ, QT_QPA_PLATFORM='offscreen', XDG_CACHE_HOME=tmp))
        print(f'{name} passed')
