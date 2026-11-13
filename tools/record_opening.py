#!/usr/bin/env python3
"""Record the game opening (new career -> first reply wheel) for origin x reputation variants.

Drives the live game through the dev harness (docs/dev-harness.md, `just arm`, port 8775) from
the main menu: New career, confirm the default male John Shepard, OK on the options page; starts
the recorder right before that OK; sets the background (global int 1 = origin, int 2 =
reputation) while the world loads, before the background dialogue picks its first line; stops at
the Joker conversation's first reply wheel; returns to the main menu for the next run.

    python tools/record_opening.py --origin 1 --reputation 2
    python tools/record_opening.py --all            # the 9 combinations
Output: C:/LE1Capture/me1le_opening_m_<origin>_<reputation>.* (the recorder adds the prefix).
"""
import argparse
import shutil
import sys
import time
import urllib.parse
import urllib.request
from pathlib import Path

BASE = "http://127.0.0.1:8775"
ORIGINS = {1: "spacer", 2: "colonist", 3: "earthborn"}
REPUTATIONS = {1: "survivor", 2: "warhero", 3: "ruthless"}
MIN_FREE_GB = 8
MARK_WATCH ="InterpolationStarted,InterpolationFinished,Conversation,Movie,Bink,Cinematic,IntroText,BlackScreen,Loading"


def get(path, timeout=20, **query):
    url = BASE + path + ("?" + urllib.parse.urlencode(query) if query else "")
    with urllib.request.urlopen(url, timeout=timeout) as r:
        return r.read().decode("utf-8", "replace")


def speech_cursor():
    return int(get("/speech", since=10**9).split("\n")[0].split()[-1])


def speech_since(cursor):
    lines = get("/speech", since=cursor).splitlines()[1:]
    return [l.split(": ", 1)[1] if ": " in l else l for l in lines]


def wait_speech(cursor, needle, timeout):
    end = time.time() + timeout
    while time.time() < end:
        if any(needle in l for l in speech_since(cursor)):
            return True
        time.sleep(0.5)
    return False


def key(keys, settle=1.2):
    get("/input", keys=keys)
    time.sleep(settle)


def wait_status(needle, timeout):
    end = time.time() + timeout
    while time.time() < end:
        try:
            if needle in get("/status", timeout=10):
                return True
        except Exception:
            pass
        time.sleep(1)
    return False


def fail(msg):
    sys.exit(f"FAILED: {msg}")


def record(origin, reputation, out_dir, ffmpeg):
    name = f"opening_m_{ORIGINS[origin]}_{REPUTATIONS[reputation]}"
    print(f"== {name}", flush=True)
    # `open entrymenu` lands on the "press any key" splash first.
    end = time.time() + 120
    while time.time() < end:
        st = get("/status", timeout=10)
        if "navigator: attached (main menu)" in st:
            break
        if "tag=Splash" in st and "FOCUS" in st.split("tag=Splash", 1)[1].split("\n", 1)[0]:
            key("Enter", 3)
        time.sleep(1)
    else:
        fail("not at the main menu")
    time.sleep(2)

    # Main menu: item 2 = New career.
    c = speech_cursor()
    key("Home", 1.0)
    key("Down", 1.5)
    if not any(l.startswith("Новая игра") or l.startswith("New") for l in speech_since(c)):
        fail(f"main menu: expected New career, heard {speech_since(c)}")
    c = speech_cursor()
    key("Enter", 2)
    if not wait_speech(c, "N7", 60):
        fail("identity screen did not come up")
    # Confirm John Shepard, name, profile, confirm -> options page.
    c = speech_cursor()
    for _ in range(4):
        key("Enter", 3.5)
    if not wait_speech(c, "Options", 20):
        fail(f"options page did not come up: {speech_since(c)}")
    c = speech_cursor()
    key("End", 1.5)
    if not any(l.startswith("Ок") or l.startswith("OK") for l in speech_since(c)):
        fail(f"options page: expected OK, heard {speech_since(c)}")

    get("/trace", watch=MARK_WATCH)
    started = get("/record", out=f"{out_dir}/{name}", ffmpeg=ffmpeg)
    print(started.strip(), flush=True)
    if not started.startswith("recording"):
        fail(started)
    c = speech_cursor()
    get("/input", keys="Enter")
    get("/record", mark="new-game-ok")

    # Set the background as soon as the new world's plot table answers, and keep setting it until
    # the dialogue's first line (character creation may write it again while the world loads).
    first_line = False
    end = time.time() + 90
    while time.time() < end and not first_line:
        try:
            st = get("/status", timeout=5)
            if "map: BIOA_PRO00" in st and "plot table: yes" in st:
                get("/plot", timeout=5, kind="int", id=1, set=origin)
                get("/plot", timeout=5, kind="int", id=2, set=reputation)
        except Exception:
            pass
        first_line = any(":" in l and not l.startswith("Ок") for l in speech_since(c))
        time.sleep(0.3)
    if not first_line:
        get("/record", stop=1, timeout=200)
        fail("the background dialogue never started")
    o = get("/plot", kind="int", id=1).strip()
    r = get("/plot", kind="int", id=2).strip()
    get("/record", mark=f"background {o}; {r}")
    print(f"first line: {speech_since(c)[0][:80]} | {o}; {r}", flush=True)

    if not wait_speech(c, "Replies", 400):
        print("WARNING: no reply wheel within 400 s; stopping anyway", flush=True)
    time.sleep(1.5)
    summary = get("/record", stop=1, timeout=200)
    get("/trace", watch="")
    print(summary.strip(), flush=True)

    # Back to the main menu for the next run.
    get("/exec", cmd="open entrymenu")
    return name


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--origin", type=int, choices=ORIGINS)
    ap.add_argument("--reputation", type=int, choices=REPUTATIONS)
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--skip-existing", action="store_true", help="skip variants already recorded")
    ap.add_argument("--out", default="C:/LE1Capture")
    args = ap.parse_args()
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        sys.exit("ffmpeg not on PATH")
    if args.all:
        combos = [(o, r) for o in ORIGINS for r in REPUTATIONS]
    elif args.origin and args.reputation:
        combos = [(args.origin, args.reputation)]
    else:
        sys.exit("give --origin and --reputation, or --all")
    for o, r in combos:
        txt = f"{args.out}/me1le_opening_m_{ORIGINS[o]}_{REPUTATIONS[r]}.txt"  # written at a clean stop
        if args.skip_existing and Path(txt).exists():
            print(f"skip {txt}", flush=True)
            continue
        free_gb = shutil.disk_usage(args.out).free / 2**30
        if free_gb < MIN_FREE_GB:  # a 3-minute 1080p30 lossless capture is ~5.2 GB
            sys.exit(f"FAILED: only {free_gb:.1f} GB free in {args.out}; need {MIN_FREE_GB}")
        record(o, r, args.out, ffmpeg.replace("\\", "/"))


if __name__ == "__main__":
    main()
