#!/usr/bin/env python3
"""Take what the audio-description service returns into the repository, and build the narration
files the mod plays from there.

Per uploaded clip the service returns:
    <clip> description script.txt   "MM:SS  text" lines, English
    <clip> description audio.m4a    the narration alone, as long as the clip, starting at its t0
(the "combined audio" is game + narration remixed and of no use to the mod).

`--import` stores them as audio-description/<clip>.txt and <clip>.m4a with the spans the mod
covers itself (CUTS) already taken out: the service describes on-screen text from the picture
("Russian text on black: ..."), while the mod reads that text from the game in the game's language
(src/le1/game/cinematic_text_impl.inl). Those script lines are dropped and that audio is silenced (the
clip keeps its length, so its times stay the clip's times). The service's originals are not kept.

`--dest` builds 16-bit 48 kHz mono WAV, <dest>/LE1Access/AD/<clip>.wav, loaded by src/common/ad_player.cpp.

    python tools/build_ad.py --import "%USERPROFILE%/Downloads"   # take the service's files
    python tools/build_ad.py --dest "<game>/Game/ME1/Binaries/Win64/ASI"
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO_AD = HERE.parent / "audio-description"

# clip -> [(from, to, why)], seconds of the clip. A span must lie in a pause of the narration, so a
# hard mute cannot click.
CUTS = {
    "me1le_opening_normandy": [
        # Script 00:00-00:15 describe the intro-text card; its voice ends at 16.9 s and the next
        # line (the logo, 00:18) starts at 18.0 s.
        (0.0, 17.4, "intro text card, read by the mod"),
    ],
}
LINE = re.compile(r"\s*(\d+):(\d+)\s+(.*)")


def cut_script(text, cuts):
    kept, dropped = [], []
    for line in text.splitlines():
        m = LINE.match(line)
        t = int(m.group(1)) * 60 + int(m.group(2)) if m else None
        (dropped if t is not None and any(a <= t < b for a, b, _ in cuts) else kept).append(line)
    return "\n".join(kept).strip("\n") + "\n", dropped


def import_from(folder):
    REPO_AD.mkdir(exist_ok=True)
    for script in sorted(Path(folder).glob("me1le_* description script.txt")):
        clip = script.name.split(" description ")[0]
        audio = script.with_name(f"{clip} description audio.m4a")
        if not audio.exists():
            print(f"{clip}: script without '{audio.name}', skipped")
            continue
        cuts = CUTS.get(clip, [])
        text, dropped = cut_script(script.read_text(encoding="utf-8-sig"), cuts)
        (REPO_AD / f"{clip}.txt").write_text(text, encoding="utf-8", newline="\n")
        out = REPO_AD / f"{clip}.m4a"
        if cuts:
            mutes = ",".join(f"volume=enable='between(t,{a},{b})':volume=0" for a, b, _ in cuts)
            partial = Path(tempfile.gettempdir()) / f"{clip}.partial.m4a"
            subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", str(audio),
                            "-af", mutes, "-c:a", "aac", "-b:a", "160k", "-movflags", "+faststart",
                            str(partial)], check=True)
            partial.replace(out)
        else:
            out.write_bytes(audio.read_bytes())
        print(f"{clip}: imported" + "".join(f"\n    cut {a:.1f}-{b:.1f} s ({why})" for a, b, why in cuts)
              + "".join(f"\n    - {l.strip()}" for l in dropped))


def build(clip, dest):
    out = dest / "LE1Access" / "AD" / f"{clip}.wav"
    out.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", str(REPO_AD / f"{clip}.m4a"),
                    "-ac", "1", "-ar", "48000", "-c:a", "pcm_s16le", str(out)], check=True)
    print(f"{clip}: {out}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--import", dest="import_dir", help="folder with the service's downloads")
    ap.add_argument("--dest", help="the game's Binaries/Win64/ASI folder")
    args = ap.parse_args()
    if not args.import_dir and not args.dest:
        sys.exit("give --import and/or --dest")
    if args.import_dir:
        import_from(args.import_dir)
    if args.dest:
        for m4a in sorted(REPO_AD.glob("me1le_*.m4a")):
            build(m4a.stem, Path(args.dest))


if __name__ == "__main__":
    main()
