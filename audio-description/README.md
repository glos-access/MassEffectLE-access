# Audio description

What the audio-description service returned for each captured clip (docs/cutscene-capture.md):

- `<clip>.txt`: the description script, `MM:SS  text` lines (English), times from the clip's
  first frame.
- `<clip>.m4a`: the narration alone, as long as the clip.

`<clip>` is the uploaded video's name (`me1le_opening_normandy`, ...). These are the sources: the
mod plays WAVs built from them (`just ad-install`, `tools/build_ad.py`, which also silences the
spans the mod reads itself, e.g. the intro-text card).

New clips: `just ad-import` (from Downloads, or `just ad-import <folder>`), then `just ad-install`.
