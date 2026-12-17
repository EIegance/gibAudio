<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/logo/readme-dark.svg">
    <img alt="gibAudio" src="assets/logo/readme-light.svg" width="300">
  </picture>
</p>

<p align="center">
  <b>Low-latency voice processing for Windows, built to stay out of the way while you game.</b><br>
  Noise gate, AI noise removal, EQ, compressor and multiband distortion for your mic in every app,<br>
  plus an EQ for your headphones or speakers, with live graphs so you can set things by eye.
</p>

<p align="center">
  <a href="https://github.com/EIegance/gibAudio/releases/latest"><b>Download for Windows</b></a>
  &nbsp;·&nbsp; Windows 10/11, 64-bit &nbsp;·&nbsp; GPL-3.0
</p>

![gibAudio: the noise gate](docs/img/gate.png)

## Features

- **Input → Gate → AI Denoise → EQ → Compressor → Drive → Output.** While the gate is
  closed everything after it sleeps, so background noise between sentences costs
  almost no CPU.
- **Noise gate**: open/close thresholds (hysteresis), attack/hold/release, range,
  sidechain high-pass. The scrolling scope shows your mic level, the gate's
  decisions and its gain envelope, and you drag the threshold lines directly.
  "Set from noise floor" sets the threshold for you.
- **8-band EQ**: bell, shelves, low/high cut (12–48 dB/oct), notch, drawn over a
  live pre/post spectrum with draggable nodes.
- **Playback EQ for your headphones or speakers** (a Peace / Equalizer APO replacement
  that imports their configs). A **base** EQ corrects your earbuds; a **mode** on top
  (Gaming - Footsteps, Gaming - Immersive, Music, Movie, Night, Voice - Podcast, Bass
  Boost, or your own) adds its own bands plus **enhancements**: virtual speakers (a head
  model, so sound comes from in front of you), footstep/detail lift, blast taming, a
  loudness leveler and stereo width. Everything on the playback side adds **zero latency**:
  in-place filters, no buffering, no lookahead (the tests check it sample by sample). Like
  Peace, nothing rides your level unless you switch on the optional clip guard.
- **Compressor + Leveler**: soft knee, auto makeup, parallel mix. The Leveler lifts
  quiet speech toward a target (e.g. -30 dB), never boosts anything below a floor, and
  pushes sounds under the floor (room noise, breaths, distant sounds) further down with
  a gentle expander that fades instead of chopping. The gain map shows the leveling
  window and the push-down zone; the history shows boost and reduction.
- **AI Denoise** (optional, off by default): Xiph's RNNoise neural network removes noise
  under your voice and in word tails, also noise that changes (keyboards, fans, traffic,
  a TV), and needs no learning. It sits after the
  gate, so it only runs while you talk: ~0.7-0.9% CPU then, almost nothing between
  phrases. Adds a fixed ~30 ms latency while on; STRENGTH blends in the original.
- **Presets**: 18 full-chain voice presets (podcast, streamer, deep/bright voice,
  noisy room, whisper, vintage, telephone...) plus teaching presets for every module,
  and your own presets. Undo/redo (Ctrl+Z / Ctrl+Y) for every change, reset per knob,
  module or everything, and typed values ("1.2k", "-3 db").
- **Settings** (gear icon): several UI styles to pick from, close/minimize to the tray,
  always on top, and *Start with Windows* (optionally hidden in the tray). The tray
  icon's menu opens the window, toggles Bypass or quits.
- **Drive**: 1–6 band distortion and saturation with 27 styles in 7 families: tube
  (glow, warm, drive, sputter), tape (clean, mellow, worn), iron (transformers), amp
  (edge, crunch, hot, fuzz), clip (soft, knee, hard), shape (exciter, half wave, octave,
  foldback) and lo-fi (radio, telephone, megaphone, torn speaker, bit crush, rate crush,
  robot ring modulator). Per band: drive, tone, bias, dynamics (your level moves the
  drive), a tuned feedback resonance, mix and level; an LFO and an envelope follower can
  move drive, tone, mix and level of every band. Phase-compensated Linkwitz-Riley
  crossovers, Off/2x/4x oversampling, auto gain, and everything glides or crossfades when
  you change it. 42 presets from "Subtle Warmth" to "Megaphone" and "Robot Voice". The
  CPU cost is shown per band, per option (oversampling, modulation) and in total.
- **Input stage**: "mono from input 1" for interfaces that show up as stereo with
  the mic on the left only (e.g. M-Audio M-Track Solo), so you no longer need a VST
  for that. It also detects which channel your mic is on.

| | |
|---|---|
| ![EQ](docs/img/eq.png) **EQ** over the live spectrum | ![Compressor](docs/img/comp.png) **Compressor + Leveler** |
| ![Drive](docs/img/color.png) **Drive**, six bands | ![Drive: the style picker](docs/img/drive-styles.png) **Drive**: 27 styles |
| ![AI Denoise](docs/img/ai-denoise.png) **AI Denoise** | ![Playback EQ](docs/img/playback.png) **Playback EQ**: base + gaming mode |

### Layouts

The classic layout above is the default. Settings > LAYOUT (PREVIEW) has eight more ways
to arrange the same controls, among them a pedalboard and a sidebar:

| | |
|---|---|
| ![Pedalboard layout](docs/img/pedalboard.png) **Pedalboard** | ![Sidebar layout, Matte Cream style](docs/img/sidebar-light.png) **Sidebar** (Matte Cream style) |

## Performance

Measured with `gibdsp_bench` (mono, 48 kHz, 10 ms blocks, one desktop core):

| Configuration | CPU (% of one core) |
|---|---|
| Full default chain while talking | ~0.17% |
| Full chain during silence (gate closed, downstream asleep) | ~0.03% |
| Drive, 1 band, 2x oversampling | ~0.13% |
| Drive, 3 bands, 2x oversampling (a typical preset) | ~0.3% |
| Drive, 6 bands, 4x, simple styles | ~1.5% |
| Drive, 6 bands, 4x, the heaviest style + feedback + modulation on every band (worst case) | ~2.6% |

Per-style and per-option numbers: `drive_tests --bench`.

The DSP adds **zero latency** except AI Denoise (~30 ms, only while it is on) and Drive's oversampling (0.64 ms at 2x, 0.79 ms at 4x; none when it is off). The UI
caps itself at 60 fps (30 in the background), draws nothing while minimized, and
the audio thread stops producing visualization data when no one is looking.

## Install

Download **`gibAudio-<version>-Setup.exe`** from
[Releases](https://github.com/EIegance/gibAudio/releases) and run it. It's a single
offline installer (Windows 10/11, 64-bit): pick the install folder and whether to add
gibAudio to the Start menu, the desktop, and Windows startup.

When gibAudio opens for the first time, a short setup wizard walks you through it:

1. what you want: mic effects (most people), mic + an EQ on your headphones/speakers,
   or just trying it out without installing anything;
2. a look (dark or light);
3. which mic: talk, and the level bar that moves is yours;
4. one administrator prompt installs the effect on your mic (and output, if chosen);
5. a starting sound, a few quiet seconds so the gate fits your room, and whether to
   switch on AI Denoise.

Run it again any time from **Settings > Run setup again**. To take gibAudio off one device:
**Settings > Remove from this mic**, or **Remove from this device** on the Playback page.
Uninstalling (Windows Settings > Apps) removes gibAudio from every device. Each way puts
back whatever it replaced, Equalizer APO included.

> **Notes.** The installer and the audio effect aren't code-signed yet, so Windows
> SmartScreen may say "Windows protected your PC" (choose *More info > Run anyway*), and
> the setup wizard turns on Windows' setting for unsigned audio effects
> (`DisableProtectedAudioDG`, which Equalizer APO also needs).

## Using it

### Option A: system-wide on your mic (APO, recommended)

The setup wizard does this for you; the command-line tool is for scripting and troubleshooting.

The gibAudio APO runs inside Windows' own audio engine, like Equalizer APO does.
Every app that records from your mic (Discord, OBS, games) gets the processed voice
directly, with no virtual cable and no added latency.

```powershell
gibAudioApoSetup.exe list                      # find your mic's endpoint GUID
gibAudioApoSetup.exe install {endpoint-guid}   # as administrator; restarts the audio service
gibAudioApoSetup.exe status
gibAudioApoSetup.exe uninstall {endpoint-guid} # restores the previous effect settings
```

Then open `gibAudio.exe`. It finds the installed APO and controls it live. Settings
are stored in `%ProgramData%\gibAudio\endpoints\` and apply from boot, even without the UI.
gibAudio never runs its own chain on a mic that already has the APO (that would process
your voice twice): picking that mic switches to controlling the APO, and **LISTEN** plays
the processed mic on any output.

- Unsigned APOs need `DisableProtectedAudioDG = 1` (Equalizer APO sets this too).
- Apps that use exclusive mode or kernel streaming (e.g. Voicemeeter's **KS** driver
  type) bypass APOs. Pick **WDM** or **MME** for that input in Voicemeeter.

### Option B: standalone + virtual cable

1. Run `gibAudio.exe`, pick your mic under **INPUT**.
2. Set **SEND TO** to a virtual input such as *Voicemeeter Input (VAIO)* or *CABLE Input*.
3. In Discord/OBS/your game, choose the matching virtual output (*Voicemeeter Out B1*,
   *CABLE Output*) as the microphone.

UI settings are saved to `%APPDATA%\gibAudio\settings.ini`.

## Building

Requires Visual Studio 2022 (or Build Tools) with the C++ workload. CMake and Ninja
from the VS install are used automatically.

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1            # Release
build\Release\gibdsp_tests.exe                                         # DSP tests
build\Release\drive_tests.exe                                          # Drive module: every style, presets, CPU per style
build\Release\gibdsp_bench.exe                                         # CPU benchmark
build\Release\gibAudio.exe --demo                                      # synthetic voice, no mic needed
```

Installer: `scripts\package.ps1` builds Release into `build\pkg`, runs every test, and writes
`dist\gibAudio-<version>-Setup.exe` with [Inno Setup 6](https://jrsoftware.org/isinfo.php)
(`winget install JRSoftware.InnoSetup`). The version is `GIB_VERSION_LABEL` in `CMakeLists.txt`.

Developer flags: `--module input|gate|ai|eq|comp|drive|output`, `--set key=value`,
`--snapshot out.png` (renders ~2 s of the demo and saves a screenshot), `--live`.

## License

GPL-3.0. See [LICENSE](LICENSE). Bundled third-party code (RNNoise, Dear ImGui) keeps its
own license: see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
