#!/usr/bin/env python3
"""Run the production FaceSignals logic with a host JDK, without Android or MediaPipe."""

from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
JAVA = HERE.parents[2] / "obs-studio/frontend/cmake/android/java/com/obsproject/studio"


def main():
    compiler = ["javac"] if shutil.which("javac") else ["java", "-m", "jdk.compiler/com.sun.tools.javac.Main"]
    with tempfile.TemporaryDirectory() as classes:
        subprocess.run([
            *compiler, "-Xlint:all", "-Werror", "-encoding", "UTF-8", "-d", classes,
            JAVA / "FaceSignals.java", HERE / "FaceSignalsTest.java",
        ], check=True)
        subprocess.run(["java", "-ea", "-cp", classes, "com.obsproject.studio.FaceSignalsTest"], check=True)


if __name__ == "__main__":
    main()
