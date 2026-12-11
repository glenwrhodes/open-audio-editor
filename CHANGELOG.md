# Changelog

## [Unreleased]

- Live visuals in the effect dialogs, redrawn as settings change and following the preview playhead:
  - Compressor, Hard Limiter, Noise Gate: transfer curve with draggable threshold, ratio, make-up, ceiling
    and floor handles; a live dot and trail ride the curve; IN/OUT/GR meters; a history box of input,
    output and gain reduction.
  - High-Pass, Low-Pass, Parametric EQ Band, Graphic EQ, Hum Remover: the exact response curve over the
    spectrum before and after, with draggable nodes (mouse wheel sets Q) and a live analyzer.
  - Noise Reduction, DeEsser: spectrum before and after, with what's removed shaded red.
  - Studio Reverb, Echo: room decay or echo train with RT60, plus a "comet" view: what has played on the
    left, now in the middle, and how the current moment will ring out on the right.
  - Chorus, Flanger, Phaser: pink noise through the effect as a spectrogram, with the LFO drawn on top.
  - Amplify, Normalize, Match Loudness, fades, restoration and time effects: waveform before and after,
    clipping in red, and the change in peak, loudness and length. Drag to set gain or the target peak.
  - Pitch Shift: a keyboard showing where A4 lands; click a key to pick the target note.
- Effect previews loop, and changing a setting while previewing re-renders it from the same spot.
- Echo now has real feedback (repeats that die away) instead of a single repeat.

- Edit > Snap Selection to Zero Crossings (Shift+Z): moves both selection edges to the nearest point where
  the waveform crosses zero, so cuts, deletes and pastes don't click.

## [0.1.0] - 2026-12-11

First build.

- Waveform editor: per-channel lanes, overview strip, zoom to the sample, editable selection fields.
- Spectral frequency display (log-frequency STFT) with frequency and note readout under the pointer.
- Open anything FFmpeg decodes, including the audio of video files; save WAV, FLAC, AIFF, MP3, AAC (M4A),
  Ogg Vorbis and Opus.
- Unlimited undo; cut, copy, paste, paste to new, mix paste, delete, crop, insert silence, convert sample type.
- Markers that follow edits.
- 31 effects across amplitude, dynamics, filter and EQ, restoration, time and pitch, modulation, reverb and
  special, each with preview and remembered settings. Repeat last effect with Ctrl+R.
- Tone, noise and silence generators.
- Amplitude statistics with ITU-R BS.1770 integrated loudness and loudness range; frequency analysis.
- Playback with loop and level meters; recording from the default input.
