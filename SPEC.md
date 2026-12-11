# Open Audio Editor: functional spec

A free, native desktop audio editor in the spirit of Adobe Audition, built the same way as
Open Media Encoder: C++17, Qt 6 Widgets, FFmpeg bundled next to the executable, CMake + Ninja with
the Qt MinGW kit, a `build.ps1` one-step build, Inno Setup installer and a portable zip.

Copyright (c) Tiny Moosh Games Inc. MIT License.

Legend: **[v1]** is in the first build in this repo, **[v2]** and **[v3]** are planned.

---

## 1. Design principles

- **Open anything, save anything.** Anything FFmpeg can decode (WAV, FLAC, MP3, M4A/AAC, OGG,
  Opus, AIFF, WMA, and the audio track of video files) opens directly. No "install a library first"
  step like Audacity's FFmpeg prompt: FFmpeg ships with the app.
- **32-bit float internally.** Every document is kept as planar float samples in memory, so edits
  and effects never clip or lose precision until export.
- **Every change is undoable.** Each edit is stored as "replace range A with B", so undo costs
  memory in proportion to what changed, not the whole file.
- **No selection means the whole file.** Effects apply to the selection, or to the whole file
  when nothing is selected, the same as Audition.
- **Dark, dense, keyboard-first UI** matching Open Media Encoder's theme.

## 2. Workspace layout

| Area | Contents |
|---|---|
| Menu bar | File, Edit, Effects, Generate, Analyze, View, Help |
| Toolbar | Open, Save, Undo/Redo, Cut/Copy/Paste, Zoom, Waveform/Spectral toggle |
| Files panel (left dock) **[v1]** | Every open file, with an asterisk when unsaved; click to switch, double-click to close |
| Markers panel (left dock) **[v1]** | Markers list: time, name; double-click jumps; rename inline; delete |
| Editor (centre) **[v1]** | Overview strip of the whole file, time ruler, one lane per channel, horizontal scrollbar |
| Transport bar **[v1]** | Go to start, play/pause, stop, record, loop, go to end, big time readout, selection start/end/duration |
| Level meters (bottom) **[v1]** | Stereo peak meters with peak hold, -60 to 0 dBFS, during playback and recording |
| Status bar **[v1]** | Sample rate, channels, duration, size in memory, selection length |
| Effects Rack (right dock) **[v2]** | Up to 16 chained real-time effects with bypass, wet/dry, presets; "Apply" bakes them in |
| History panel **[v2]** | Clickable undo history |
| Media Browser **[v2]** | Folder tree with click-to-audition |

## 3. Waveform editor

### 3.1 Display **[v1]**
- Per-channel waveform lanes with min/max peak rendering from a multi-resolution peak cache, and
  sample-accurate line drawing (dots at each sample) when zoomed in past one sample per pixel.
- **Spectral frequency display**: STFT spectrogram per channel (Hann window, log-dB colour map,
  linear or log frequency axis), toggle with `D`. Waveform + spectral split view.
- Time ruler with adaptive tick spacing; time format h:mm:ss.mmm (samples and bars/beats in v2).
- Overview bar showing the whole file and the visible window; drag it to scroll.
- Amplitude grid lines at -6 dB and centre line; clipped samples drawn in red.

### 3.2 Navigation **[v1]**
- Mouse wheel zooms around the pointer; Shift+wheel scrolls; Ctrl+wheel zooms amplitude (v2).
- `=`/`-` zoom in/out, `\` zoom to fit, `Ctrl+E` zoom to selection.
- Home/End move the cursor to start/end; Space plays/stops from the cursor; the view follows the
  playhead while playing.

### 3.3 Selection **[v1]**
- Click sets the cursor; drag selects; Shift+click extends; double-click selects all.
- Selection fields in the transport bar are editable (type exact start/end/duration).
- Single-channel selection (top/bottom edge of a lane) **[v2]**.
- Snap to markers and zero crossings **[v2]**.

### 3.4 Editing **[v1]**
- Undo / Redo (unlimited, memory-bounded).
- Cut, Copy, Paste (replaces the selection or inserts at the cursor), Paste to New file, Mix Paste
  (overlays the clipboard onto the existing audio with a gain).
- Delete, Crop (trim to selection), Insert Silence, Select All, Deselect.
- Convert Sample Type: sample rate (high-quality FFmpeg soxr/swr resampling) and channel count
  (mono mixdown, mono to stereo).
- Markers: add at cursor (`M`), add one per selection edge, rename, delete, jump next/previous.
- **[v2]** Ranges: markers with a length; export each range as its own file; "Split at markers".
- **[v2]** Auto-heal: crossfade every edit boundary over a few ms to remove clicks.

### 3.5 Recording **[v1]**
- Record from the default input device; when you stop, the take is inserted at the cursor
  (or into a new file when nothing is open), as one undo step.
- Live input meters while recording.
- **[v2]** Device picker, punch-in over a selection, pre-roll, input monitoring.

## 4. Effects

All effects open a parameter dialog with **Preview** (plays the processed selection) and
**Apply**. Native DSP effects run in C++; the rest pipe the audio through the bundled FFmpeg's
filter graph, which gives high-quality implementations without extra dependencies.

| Group | Effect | Engine | Phase |
|---|---|---|---|
| Amplitude | Amplify (dB) | native | v1 |
| | Normalize (peak dBFS, all channels together or each channel) | native | v1 |
| | Match Loudness (target LUFS, true-peak ceiling; ITU-R BS.1770 measured natively) | native | v1 |
| | Fade In / Fade Out (linear, logarithmic, exponential, S-curve) | native | v1 |
| | Envelope (draw a gain curve) | native | v2 |
| Dynamics | Dynamics Compressor (threshold, ratio, attack, release, knee, make-up) | native | v1 |
| | Hard Limiter (ceiling, release, look-ahead) | native | v1 |
| | Noise Gate (threshold, attack, hold, release, floor) | native | v1 |
| Filter & EQ | High-pass / Low-pass (12/24/48 dB/oct) | native biquads | v1 |
| | Parametric band (peak, low shelf, high shelf, notch) | native biquads | v1 |
| | 10-band Graphic EQ (31 Hz to 16 kHz, ±12 dB) | native biquads | v1 |
| | Parametric EQ with draggable curve | native | v2 |
| Restoration | Noise Reduction (FFT noise floor reduction) | FFmpeg afftdn | v1 |
| | Noise Reduction with captured noise print | native spectral subtraction | v2 |
| | Click/Pop Remover | FFmpeg adeclick | v1 |
| | DeClipper | FFmpeg adeclip | v1 |
| | DeEsser | FFmpeg deesser | v1 |
| | Hum Remover (50 or 60 Hz + harmonics) | native notches | v1 |
| | DC Offset removal | native | v1 |
| | Spectral repair: lasso/brush a region in the spectral view and attenuate it | native | v3 |
| Time & Pitch | Stretch (tempo without pitch) | FFmpeg atempo | v1 |
| | Pitch Shift (semitones, tempo kept) | FFmpeg asetrate+atempo | v1 |
| | Speed (varispeed, pitch follows) | FFmpeg aresample | v1 |
| Delay & Modulation | Echo (delay, decay, feedback) | FFmpeg aecho | v1 |
| | Chorus, Flanger, Phaser | FFmpeg | v1 |
| Reverb | Studio Reverb (room size, damping, width, wet/dry) | native Freeverb-style | v1 |
| | Convolution Reverb (load impulse response) | FFmpeg afir | v2 |
| Special | Reverse, Invert, Silence, Swap Channels | native | v1 |
| | Stereo Width | FFmpeg stereotools | v1 |
| | VST3 plug-in hosting | VST3 SDK | v3 |

**[v2]** Effect presets per effect, and "Favorites": recorded chains of effects + parameters
that run with one click or in batch.

## 5. Generate **[v1]**
- Silence (duration), Tone (sine/square/sawtooth/triangle, frequency, amplitude, duration),
  Noise (white/pink/brown, amplitude, duration). Inserted at the cursor, or as a new file.
- **[v2]** DTMF tones, speech (text to speech through the OS voice).

## 6. Analyze **[v1]**
- **Amplitude Statistics** for the selection or file: per-channel peak dBFS, RMS dBFS, DC offset,
  clipped samples, minimum/maximum sample value, integrated loudness (LUFS), loudness range
  (LRA), and duration.
- **Frequency Analysis**: averaged FFT spectrum of the selection (1024 to 16384 points, Hann),
  log-frequency plot with hover readout of frequency, note name and level.
- **[v2]** Phase/correlation meter, live spectrum during playback, loudness meter (momentary,
  short-term, integrated) during playback.

## 7. Files and formats

- **Open [v1]**: anything FFmpeg decodes, including the audio of video files; drag and drop onto
  the window; recent files list.
- **Save / Save As / Export [v1]**: WAV (16-bit, 24-bit, 32-bit float), FLAC, AIFF, MP3
  (CBR 128 to 320 kbps or VBR), AAC/M4A, Ogg Vorbis, Opus. Save writes back in the file's own
  format; Export never changes which file the document points to. Export Selection writes only the
  selection.
- Unsaved-changes prompts on close and quit **[v1]**.
- **[v2]** Metadata editing (title, artist, album, BWF), batch process (run a Favorite across a
  folder, like Open Media Encoder's queue), session files (`.oaes`) that keep undo history and
  markers.

## 8. Multitrack view **[v2]**
- Non-destructive multitrack session: tracks with volume, pan, mute, solo, arm; clips that can be
  moved, trimmed, split, faded and crossfaded; per-track effects racks and sends; buses; master.
- Automation lanes (volume, pan, effect parameters).
- Mixdown to a new file or straight to export.
- Open a clip in the waveform editor and back.

## 9. Command line **[v2]**
Same idea as Open Media Encoder's CLI:
`OpenAudioEditor.exe --apply "normalize=-1; fadein=2; loudness=-16" in.wav --out out.mp3`
for scripted processing from other tools (Video Studio, Documentary Maker).

## 10. Architecture

```
src/
  core/            No widgets. Testable with QtTest.
    AudioBuffer    Planar float samples, slice/insert/remove/replace.
    FFmpeg         Locate the bundled ffmpeg/ffprobe; probe, decode to f32, encode, run filter graphs.
    Dsp            Native DSP: gain, fades, biquads, dynamics, reverb, generators, resample.
    Loudness       ITU-R BS.1770 K-weighted integrated loudness and LRA.
    Analysis       Stats, FFT, averaged spectrum, STFT column for the spectral view.
    Effects        Registry: id, name, group, parameter definitions, apply().
    Document       Buffer + path + format + markers + selection + undo stack (replace-range commands).
    PeakCache      Min/max pyramid for fast waveform drawing.
    AudioEngine    Qt Multimedia playback (QAudioSink pull mode, resample/remap to the device) and
                   recording (QAudioSource).
  ui/              Theme (shared look with Open Media Encoder), MainWindow, WaveformView,
                   OverviewBar, TransportBar, LevelMeter, EffectDialog (built from parameter
                   definitions), ExportDialog, StatsDialog, SpectrumDialog, panels.
tests/tst_core.cpp  DSP, edit/undo, loudness, decode/encode round trips through FFmpeg.
```
