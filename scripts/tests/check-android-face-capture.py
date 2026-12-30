#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the latest completed, model-free Camera2 diagnostic from an Android log.

Run 'adb logcat -v raw -s OBS-face:I > face.log' before starting the test.
Start the diagnostic in OBS. Wait for frames, then switch to the chosen game
for at least 10 minutes plus 5 seconds (sampling margin). Return to OBS.
Repeat until there are five complete round trips, allowing at least two
samples (~5 seconds) on each side. Stop the diagnostic, wait for the stop
line, interrupt logcat and run this script with face.log. Record the device,
game and Android version separately. This checks OBS visibility and frame
timestamps only. It cannot identify the game or verify image content.
"""
import argparse
from pathlib import Path
import re

EVENT = re.compile(r"\b(open|visibility|sample|stop) session=(\d+) (.*)")


def verify(lines):
    session = None
    previous = None
    started = None
    longest = trips = 0
    in_game = stopped = False
    for line in lines:
        event = EVENT.search(line)
        if not event:
            continue
        kind, ident, rest = event.groups()
        data = dict(re.findall(r"(\w+)=([^ ]*)", rest))
        if kind == "open":
            session = ident if data["diagnostic"] == "true" else None
            previous = started = None
            longest = trips = 0
            in_game = stopped = False
            api = int(data["api"])
            continue
        if session is None:
            continue
        if ident != session or stopped:
            raise ValueError("mixed sessions or unexpected callback after stop")
        if kind == "stop":
            if data.get("reason", "unknown"):
                raise ValueError("diagnostic ended unexpectedly: " + rest)
            stopped = True
            continue
        if kind == "visibility":
            if data["ui"] == "true":
                started = None  # Short interruptions must split a continuous run.
            continue

        if api >= 30 and "camera" not in data["fgs"].split("|"):
            raise ValueError("missing camera foreground service type")
        frames = int(data["frames"])
        if not frames and previous is None:
            continue
        stamp, last, now = (int(data[key]) for key in ("sensorNs", "lastMs", "nowMs"))
        if min(frames, stamp, last) <= 0 or not 0 <= now - last < 5000:
            raise ValueError("stale/invalid frame: " + rest)
        if previous:
            if any(a <= b for a, b in zip((frames, stamp, last, now), previous)):
                raise ValueError("counter or timestamp stopped advancing: " + rest)
            if now - previous[3] > 5000 or last - previous[2] > 5000:
                raise ValueError("sample gap exceeds 5 seconds")
        elif data["ui"] != "true":
            raise ValueError("no foreground baseline")
        previous = frames, stamp, last, now
        if data["ui"] == "false":
            if started is None:
                started = last
            else:
                longest = max(longest, last - started)
                in_game = True
        elif data["ui"] == "true":
            if in_game:
                trips += 1
            started = None
            in_game = False
        else:
            raise ValueError("invalid visibility")
    if not stopped or not previous:
        raise ValueError("missing complete diagnostic session")
    summary = f"session={session} frames={previous[0]} longest_background_ms={longest} trips={trips}"
    if longest < 600_000 or trips < 5:
        raise ValueError("need 600 s continuous background and five round trips: " + summary)
    return summary


def self_test():
    lines = ["open session=7 diagnostic=true api=36"]
    for n, foreground in enumerate([True] + [False] * 301 + [True] + [False, False, True] * 4, 1):
        lines.append(f"sample session=7 ui={str(foreground).lower()} fgs=specialUse|camera "
                     f"frames={30*n} sensorNs={2_000_000_000*n} lastMs={2000*n} nowMs={2000*n+1}")
    lines.append("stop session=7 reason=")
    print("Synthetic test only:", verify(lines))
    for invalid in (
        lines[:-1], lines[:-4] + lines[-1:],
        lines[:100] + lines[103:],
        lines[:200] + ["visibility session=7 ui=true"] + lines[200:],
        [line.replace("ui=false", "ui=true") for line in lines],
        [line.replace("|camera", "") for line in lines],
        [re.sub("sensorNs=[0-9]+", "sensorNs=7", line) for line in lines],
        lines[:-1] + ["stop session=7 reason=error"],
    ):
        try:
            verify(invalid)
        except ValueError:
            continue
        raise AssertionError("accepted an invalid log")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path, nargs="?")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
    elif args.log:
        try:
            with args.log.open(encoding="utf-8") as stream:
                print("PASS", verify(stream))
        except (OSError, ValueError, KeyError) as e:
            raise SystemExit(f"FAIL: {e}")
    else:
        parser.error("provide a diagnostic log or --self-test")
