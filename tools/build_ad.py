#!/usr/bin/env python3
"""Turn what the audio-description service returns into the narration files the mod plays.

Per uploaded clip the service returns (kept in Z:/LE1Capture/ad):
    <clip> description script.txt   "MM:SS  text" lines, English
    <clip> description audio.m4a    the narration alone, as long as the clip, starting at its t0
(the "combined audio" is game + narration remixed and of no use to the mod).

Spans the mod covers itself are silenced (CUTS): the service describes on-screen text from the
picture ("Russian text on black: ..."), while the mod reads that text from the game in the
game's language (src/game/cinematic_text_impl.inl). Output: 16-bit 48 kHz mono WAV,
<dest>/LE1Access/AD/<clip>.wav, loaded by src/ad_player.cpp.

    python tools/build_ad.py --dest "<game>/Game/ME1/Binaries/Win64/ASI"
    python tools/build_ad.py --check        # print what would be cut, from the scripts
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

# clip -> [(from, to, why)], seconds of the clip. A span must fall in a pause of the narration.
CUTS = {
    "me1le_opening_normandy": [
        # Script 00:00-00:15 describe the intro-text card; its voice ends at 16.9 s and the next
        # line (the logo, 00:18) starts at 18.0 s.
        (0.0, 17.4, "intro text card, read by the mod"),
    ],
}


def script_lines(path):
    out = []
    for line in path.read_text(encoding="utf-8-sig").splitlines():
        m = re.match(r"\s*(\d+):(\d+)\s+(.*)", line)
        if m:
            out.append((int(m.group(1)) * 60 + int(m.group(2)), m.group(3)))
    return out


def build(clip, src_dir, dest):
    audio = src_dir / f"{clip} description audio.m4a"
    if not audio.exists():
        print(f"{clip}: no {audio.name}, skipped")
        return
    # The spans lie in pauses of the narration (see CUTS), so a hard mute cannot click.
    mutes = [f"volume=enable='between(t,{a},{b})':volume=0" for a, b, _ in CUTS.get(clip, [])]
    out = dest / "LE1Access" / "AD" / f"{clip}.wav"
    out.parent.mkdir(parents=True, exist_ok=True)
    cmd = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", str(audio), "-ac", "1", "-ar", "48000"]
    if mutes:
        cmd += ["-af", ",".join(mutes)]
    cmd += ["-c:a", "pcm_s16le", str(out)]
    subprocess.run(cmd, check=True)
    print(f"{clip}: {out}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--src", default="Z:/LE1Capture/ad")
    ap.add_argument("--dest", help="the game's Binaries/Win64/ASI folder")
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    src = Path(args.src)
    clips = sorted({p.name.split(" description ")[0] for p in src.glob("* description *")})
    for clip in clips:
        lines = script_lines(src / f"{clip} description script.txt") if (src / f"{clip} description script.txt").exists() else []
        for a, b, why in CUTS.get(clip, []):
            gone = [f"{t // 60:02d}:{t % 60:02d} {x}" for t, x in lines if a <= t < b]
            print(f"{clip}: silence {a:.1f}-{b:.1f} s ({why}):", *gone, sep="\n    ")
    if args.check:
        return
    if not args.dest:
        sys.exit("give --dest (the game's Binaries/Win64/ASI folder)")
    for clip in clips:
        build(clip, src, Path(args.dest))


if __name__ == "__main__":
    main()
