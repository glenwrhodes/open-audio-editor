# Changelog

## [Unreleased]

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
