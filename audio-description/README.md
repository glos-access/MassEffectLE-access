# Audio description

What the audio-description service returned for each captured clip (docs/cutscene-capture.md):

- `<clip>.txt`: the description script, `MM:SS  text` lines (English), times from the clip's
  first frame.
- `<clip>.m4a`: the narration alone, as long as the clip.

`<clip>` is the uploaded video's name (`me1le_opening_normandy`, ...). Spans the mod reads itself
(on-screen text such as the intro card, `CUTS` in `tools/build_ad.py`) are taken out on import:
their script lines are dropped and their audio is silent, so neither file describes them. The clip
keeps its length, so script times are clip times. The mod plays WAVs built from these files
(`just ad-install`).

New clips: `just ad-import` (from Downloads, or `just ad-import <folder>`), then `just ad-install`.
