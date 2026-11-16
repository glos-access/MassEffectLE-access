#!/usr/bin/env python3
"""Turn a recorder capture into the .mov the audio-description service accepts.

The in-game recorder (src/common/dev/recorder.h, /record on the dev harness) writes, per recording:
    <base>.mkv        H.264 lossless yuv420p, constant frame rate, starts at t0
    <base>.wav        the game's own sound (process loopback), 48 kHz float, starts at t0
    <base>.marks.tsv  seconds since t0 <TAB> text
Both streams start at the same t0, so they are muxed with no offset. Output, as for XCOM2:
H.264 lossless (-qp 0) yuv420p + ALAC 24-bit in .mov, trimmed to the requested span.

    python tools/capture_export.py D:/LE1Capture/opening
    python tools/capture_export.py D:/LE1Capture/opening --from scene-start --to scene-end
    python tools/capture_export.py D:/LE1Capture/opening --from 3.2 --to 251.0 --out D:/ad/opening.mov
"""
import argparse
import json
import shutil
import tempfile
import subprocess
import sys
from pathlib import Path

PREFIX = "me1le_"  # src/common/dev/recorder.h kFilePrefix


def read_marks(path):
    marks = []
    if path.exists():
        for line in path.read_text(encoding="utf-8").splitlines():
            t, _, text = line.partition("\t")
            try:
                marks.append((float(t), text))
            except ValueError:
                pass
    return marks


def resolve(point, marks, last):
    """A number of seconds, or a mark's text (its `last` occurrence for an end point)."""
    if point is None:
        return None
    try:
        return float(point)
    except ValueError:
        hits = [t for t, text in marks if text == point]
        if not hits:
            sys.exit(f"no mark named {point!r}; marks: {sorted({m for _, m in marks})}")
        return hits[-1] if last else hits[0]


def probe(path):
    out = subprocess.run(
        ["ffprobe", "-v", "error", "-show_entries",
         "stream=codec_type,codec_name,pix_fmt,bits_per_raw_sample,duration,nb_frames",
         "-of", "json", str(path)], capture_output=True, text=True, check=True)
    return json.loads(out.stdout)["streams"]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("base", help="capture path without extension")
    ap.add_argument("--from", dest="start", help="start: seconds or a mark name")
    ap.add_argument("--to", dest="end", help="end: seconds or a mark name")
    ap.add_argument("--out", help="output .mov (default <base>.mov)")
    args = ap.parse_args()

    base = Path(args.base)
    if not base.with_suffix(".mkv").exists() and not base.name.startswith(PREFIX):
        base = base.with_name(PREFIX + base.name)  # the recorder adds the prefix to every capture
    video, audio = base.with_suffix(".mkv"), base.with_suffix(".wav")
    for p in (video, audio):
        if not p.exists():
            sys.exit(f"missing {p}")
    marks = read_marks(Path(str(base) + ".marks.tsv"))
    start = resolve(args.start, marks, last=False)
    end = resolve(args.end, marks, last=True)
    out = Path(args.out) if args.out else base.with_suffix(".mov")
    # Built in the local temp folder, then moved: +faststart rewrites the file in place, which
    # failed on the Z: host share ("Error writing trailer").
    partial = Path(tempfile.gettempdir()) / (out.stem + ".partial.mov")

    span = []
    if start is not None:
        span += ["-ss", f"{start:.3f}"]
    if end is not None:
        span += ["-to", f"{end:.3f}"]
    # Input-side -ss/-to on both inputs keeps them on the same clock; re-encoding makes the cut
    # frame-accurate (lossless either way).
    cmd = ["ffmpeg", "-hide_banner", "-loglevel", "warning", "-y",
           *span, "-i", str(video), *span, "-i", str(audio),
           "-map", "0:v:0", "-map", "1:a:0",
           "-c:v", "libx264", "-preset", "medium", "-qp", "0", "-pix_fmt", "yuv420p",
           "-c:a", "alac", "-sample_fmt", "s32p",
           "-shortest", "-movflags", "+faststart", str(partial)]
    print(" ".join(cmd), flush=True)
    subprocess.run(cmd, check=True)
    shutil.move(str(partial), str(out))

    streams = probe(out)
    v = next((s for s in streams if s["codec_type"] == "video"), {})
    a = next((s for s in streams if s["codec_type"] == "audio"), {})
    print(f"{out}: video {v.get('codec_name')} {v.get('pix_fmt')} {v.get('duration')}s "
          f"({v.get('nb_frames')} frames), audio {a.get('codec_name')} {a.get('bits_per_raw_sample')}-bit "
          f"{a.get('duration')}s")
    if v.get("pix_fmt") != "yuv420p" or a.get("codec_name") != "alac":
        sys.exit("output does not match the service format")


if __name__ == "__main__":
    main()
