#!/usr/bin/env python3
"""Cut the opening recordings (tools/record_opening.py) into what differs and what does not.

The opening is: (a) the background dialogue (Udina, Anderson, Hackett) — different for each origin x
reputation — then (b) the intro text card, the logo and flyby, and the Joker relay scene up to the
first reply wheel — the same for everyone. So that (b) is described once:

    me1le_opening_background_m_<origin>_<reputation>.mov   per variant: first shot -> cut
    me1le_opening_normandy.mov                             once: cut -> first reply wheel

The cut is the first camera Interp that starts after the dialogue's last line (the intro-text
card's camera, `CameraActor_1`), found in each capture's marks.

    python tools/export_opening.py                      # every me1le_opening_m_* capture
    python tools/export_opening.py --check              # only print the cuts
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
DIALOGUE_SPEAKERS = ("Посол Удина", "Капитан Андерсон", "Адмирал Хэкетт",
                     "Ambassador Udina", "Captain Anderson", "Admiral Hackett")
WHEEL_MARGIN = 0.2
CUT_EVENT = "Engine.Actor.InterpolationStarted  on  CameraActor TheWorld.PersistentLevel.CameraActor_1"


def marks(path):
    out = []
    for line in path.read_text(encoding="utf-8").splitlines():
        t, _, text = line.partition("\t")
        try:
            out.append((float(t), text))
        except ValueError:
            pass
    return out


def scene_start(base, ok):
    """End of the black gap between the loading screen and the first shot (no engine event marks
    it): the loading screen and the menu before it stay out of the clip."""
    out = subprocess.run(
        ["ffmpeg", "-hide_banner", "-ss", f"{ok:.3f}", "-t", "40", "-i", str(base) + ".mkv", "-an",
         "-vf", "scale=320:-1,blackdetect=d=0.05:pix_th=0.10", "-f", "null", "-"],
        capture_output=True, text=True, errors="replace").stderr
    m = re.search(r"black_end:([0-9.]+)", out)
    return ok + float(m.group(1)) if m else None


def cuts(base):
    m = marks(Path(str(base) + ".marks.tsv"))
    ok = next((t for t, x in m if x == "new-game-ok"), None)
    start = scene_start(base, ok) if ok is not None else None
    last_line = max((t for t, x in m if x.startswith("say ") and x[4:].startswith(DIALOGUE_SPEAKERS)), default=None)
    if start is None or last_line is None:
        return None
    cut = next((t for t, x in m if t > last_line and x == CUT_EVENT), None)
    wheel = next((t for t, x in m if t > (cut or 0) and x == "say Replies"), None)
    if wheel is not None:
        wheel -= WHEEL_MARGIN  # end before the reply wheel fades in
    return start, last_line, cut, wheel


def export(base, start, end, out, force=False):
    if Path(out).exists() and not force:
        print(f"exists, skipped: {out}")
        return
    subprocess.run([sys.executable, str(HERE / "capture_export.py"), str(base),
                    "--from", f"{start:.3f}", "--to", f"{end:.3f}", "--out", str(out)], check=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dir", default="C:/LE1Capture")
    ap.add_argument("--out", help="output folder (default: --dir)")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--force", action="store_true", help="re-export clips that already exist")
    ap.add_argument("--shared-from", default="earthborn_survivor",
                    help="the variant whose recording supplies the shared Normandy part")
    args = ap.parse_args()
    folder = Path(args.dir)
    out_dir = Path(args.out) if args.out else folder

    found = {}
    for mkv in sorted(folder.glob("me1le_opening_m_*.mkv")):
        base = mkv.with_suffix("")
        variant = base.name.removeprefix("me1le_opening_m_")
        c = cuts(base)
        if not c or c[2] is None:
            print(f"{variant}: NO CUT FOUND {c}")
            continue
        start, last_line, cut, wheel = c
        print(f"{variant}: dialogue {start:.2f}-{cut:.2f} ({cut - start:.1f} s, last line {last_line:.2f}), "
              f"shared {cut:.2f}-{wheel if wheel else float('nan'):.2f}")
        found[variant] = (base, c)
    if args.check:
        return

    for variant, (base, (start, _, cut, _)) in found.items():
        export(base, start, cut, out_dir / f"me1le_opening_background_m_{variant}.mov", args.force)
    if args.shared_from in found:
        base, (_, _, cut, wheel) = found[args.shared_from]
        if wheel is None:
            sys.exit(f"{args.shared_from}: no reply wheel mark for the shared part's end")
        export(base, cut, wheel, out_dir / "me1le_opening_normandy.mov", args.force)
    else:
        print(f"no capture for --shared-from {args.shared_from}; shared part not exported")


if __name__ == "__main__":
    main()
