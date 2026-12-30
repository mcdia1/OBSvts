#!/usr/bin/env python3
"""Build and run the host-only model scanner tests with Qt 6 Core and pkg-config."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
UTILITY = HERE.parents[2] / "obs-studio" / "frontend" / "utility"


def main():
    flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "Qt6Core"], text=True)
    with tempfile.TemporaryDirectory() as build:
        binary = Path(build) / "test_models"
        subprocess.run([
            os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fPIC",
            "-I", UTILITY, HERE / "test_models.cpp", UTILITY / "Live2DModels.cpp",
            *shlex.split(flags), "-UNDEBUG", "-o", binary,
        ], check=True)
        subprocess.run([binary], check=True)


if __name__ == "__main__":
    main()
