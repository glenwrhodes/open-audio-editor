<p align="center">
  <img src="resources/icon-512.png" width="112" alt="Open Audio Editor logo">
</p>

<h1 align="center">Open Audio Editor</h1>

<p align="center">
  <strong>A free alternative to Adobe Audition.</strong><br>
  Native desktop audio editor for Windows and Linux, built on Qt 6 and FFmpeg,
  the same way as <a href="https://github.com/glenwrhodes/open-media-encoder">Open Media Encoder</a>.
</p>

<p align="center">
  <a href="https://github.com/glenwrhodes/open-audio-editor/actions/workflows/build.yml"><img alt="Build" src="https://github.com/glenwrhodes/open-audio-editor/actions/workflows/build.yml/badge.svg"></a>
  <a href="https://github.com/glenwrhodes/open-audio-editor/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/glenwrhodes/open-audio-editor?label=download&color=3ed68e"></a>
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/license-MIT-blue.svg"></a>
  <img alt="Platforms" src="https://img.shields.io/badge/platform-Windows%20%7C%20macOS%20%7C%20Linux-lightgrey">
</p>

<p align="center">
  <img src="docs/images/main-window.png" alt="Open Audio Editor main window with a selection in the waveform editor">
</p>

<p align="center">
  <img src="docs/images/compressor.png" width="49%" alt="Compressor dialog: transfer curve, meters and gain-reduction history">
  <img src="docs/images/reverb.png" width="49%" alt="Reverb dialog: room decay with RT60 and the comet view">
</p>

## Download

Get the latest version from the [Releases page](https://github.com/glenwrhodes/open-audio-editor/releases/latest):

| Platform | File |
|---|---|
| Windows 10/11 | `OpenAudioEditor-<version>-win64-setup.exe` (installer) or `-win64-portable.zip` |
| macOS 12+ (Apple silicon or Intel) | `OpenAudioEditor-<version>-macos-arm64.dmg` / `-macos-x86_64.dmg` |
| Ubuntu, Debian, Mint, Pop!_OS | `open-audio-editor_<version>_amd64.deb` |
| Any 64-bit Linux | `OpenAudioEditor-<version>-x86_64.AppImage` |

FFmpeg is bundled, so there is nothing else to install. On macOS the app isn't notarized yet: the first
time, right-click it in Applications and choose **Open**.

## What it does

- **Opens anything.** WAV, FLAC, MP3, M4A/AAC, OGG, Opus, AIFF, WMA and the audio track of video files.
  FFmpeg ships with the app, so there is nothing extra to install.
- **Waveform and spectral editing.** Per-channel lanes, an overview of the whole file, zoom down to single
  samples, and a spectral frequency display (press `D`) with frequency and note readouts under the pointer.
- **Fast, undoable editing.** Cut, copy, paste, paste to new file, mix paste, delete, crop, insert silence,
  convert sample rate and channels. Snap a selection to zero crossings for click-free cuts. Unlimited undo. Markers move with your edits.
- **31 effects**, each with a looping live Preview, remembered settings and, for most, a live visual you
  can drag: compressor transfer curves with gain-reduction history, EQ response over the spectrum,
  reverb decay with a "comet" of how each moment rings out, and more:

  | Group | Effects |
  |---|---|
  | Amplitude | Amplify, Normalize, Match Loudness (LUFS), Fade In, Fade Out |
  | Dynamics | Dynamics Compressor, Hard Limiter, Noise Gate |
  | Filter and EQ | High-Pass, Low-Pass, Parametric EQ Band, 10-band Graphic EQ |
  | Restoration | Noise Reduction, Click/Pop Remover, DeClipper, DeEsser, Hum Remover, DC Offset |
  | Time and Pitch | Stretch (keep pitch), Pitch Shift (keep length), Speed |
  | Delay and Modulation | Echo, Chorus, Flanger, Phaser |
  | Reverb | Studio Reverb |
  | Special | Reverse, Invert, Silence, Swap Channels, Stereo Width |

- **Generate** tones, white/pink/brown noise and silence.
- **Analyze**: peak, RMS, DC offset, clipped samples, integrated loudness (ITU-R BS.1770) and loudness range,
  plus a frequency analysis plot.
- **Record** from your default input straight into the file at the cursor.
- **Save** as WAV (16/24/32-bit float), FLAC, AIFF, MP3 (CBR or VBR), AAC, Ogg Vorbis or Opus.

See [SPEC.md](SPEC.md) for the full functional spec and what's planned next (effects rack, multitrack
view, batch processing, VST3).

## Keyboard

| Key | Action |
|---|---|
| Space | Play / stop (plays the selection when there is one) |
| Shift+Space | Record |
| Ctrl+L | Loop playback |
| Mouse wheel | Zoom at the pointer (Shift+wheel scrolls) |
| `=` `-` `\` | Zoom in, out, full |
| Ctrl+E | Zoom to selection |
| D | Spectral display |
| Ctrl+T | Crop to selection |
| Shift+Z | Snap the selection edges to the nearest zero crossings (click-free cuts) |
| Ctrl+Shift+V | Mix paste |
| M | Add marker (Ctrl+Left/Right jumps between markers) |
| Ctrl+Shift+N / Ctrl+Shift+G | Normalize / Amplify |
| Ctrl+R | Repeat the last effect |
| Ctrl+I / Alt+Z | Amplitude statistics / Frequency analysis |

## Building

Windows, with the Qt 6.10 MinGW kit (Qt Multimedia module included):

```powershell
.\build.ps1 -Test                 # downloads FFmpeg on first run, builds, runs the tests
.\build\OpenAudioEditor.exe
.\build.ps1 -Package -Installer   # portable zip + setup.exe in dist\
```

Linux and macOS (Qt 6.10 with Qt Multimedia, CMake, Ninja):

```sh
./scripts/fetch-ffmpeg.sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build && ctest --test-dir build
./scripts/package-linux.sh build dist    # AppImage, .deb and tar.gz
./scripts/package-macos.sh build dist    # .dmg
```

Every push builds and tests on Windows, macOS and Linux. Pushing a `v*` tag that matches the version in
`CMakeLists.txt` publishes a GitHub release with all the installers attached.

## Layout

```
src/core   Audio buffers, FFmpeg I/O, DSP, loudness and spectrum analysis, effects registry,
           documents with undo, peak cache, playback/recording engine. No widgets; covered by tests.
src/ui     Main window, waveform/spectral view, transport, meters, effect and export dialogs.
tests      QtTest suite: editing and undo, DSP accuracy, BS.1770 loudness calibration,
           FFmpeg round trips for every export format, every effect.
```

## License

MIT. Copyright © Tiny Moosh Games Inc. The bundled FFmpeg build is GPLv3; see its license in the package.
