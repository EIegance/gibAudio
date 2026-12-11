# gibAudio architecture

gibAudio is a low-latency, low-overhead real-time voice processor for Windows.
It sits between your microphone and every app that uses it (Discord, OBS, games),
and later also on your speaker/headphone output (replacing Equalizer APO + Peace).

## Design goals

1. **Latency**: the DSP adds 0 samples of latency except the optional
   oversampling in the Drive module (0.64 ms at 2x / 0.79 ms at 4x, 48 kHz).
   No lookahead, no linear-phase filters, no FFT processing in the signal path.
2. **Overhead**: the whole voice chain targets well under 1% of one CPU core.
   - Mono processing (the mic is mono; the stereo input is collapsed first).
   - Allocation-free, lock-free audio thread; denormals flushed (FTZ/DAZ).
   - **Gate first + idle skip**: once the gate is fully closed, everything after
     it is skipped, so background static between sentences costs almost nothing.
   - Visualization data is only produced while the UI is visible
     (UI heartbeat). Minimized/tray = zero analysis work, zero rendering.
3. **Quality**: double-precision biquads, smoothed parameters (no zipper noise),
   oversampled saturation with properly phase-compensated crossovers.
4. **Robustness**: the APO runs inside `audiodg.exe`, where a crash takes out all
   system audio. The DSP core is small, dependency-free and tested offline.

## Signal chain (voice)

```
 mic (stereo endpoint, e.g. M-Track Solo: mic on L only)
  │
  ▼
 Input ── channel select (Mono L / Mono R / Sum), gain, polarity
  │
 Gate  ── sidechain HPF, open/close thresholds (hysteresis), attack/hold/release, range
  │        └─ when fully closed: modules below are skipped (idle skip)
 AI    ── optional RNNoise (Xiph, 48 kHz / 10 ms frames, resampled around it at other
  │        rates); fixed ~30 ms latency while on; the network is not run while the
  │        gate is closed (the dry signal passes, crossfaded on transitions)
 EQ    ── 8 bands: bell, shelves, low/high cut (12–48 dB/oct), notch
  │
 Comp  ── feed-forward, soft knee, log-domain smooth branching detector, mix
  │
 Drive ── 1–6 bands (Linkwitz-Riley 4th-order, allpass-compensated); per band one of
  │        27 styles, drive, tone, bias, dynamics, feedback, mix, level; LFO + envelope
  │        follower; Off/2x/4x halfband FIR oversampling; auto-gain
 Output ── gain, optional soft clip
  │
  ▼
 all output channels (mono duplicated)
```

Why this order: the gate goes first so it reacts to the raw mic level (EQ and
compression would change what "background noise" looks like) and so downstream
modules can sleep while it's closed. AI Denoise comes right after the gate for the same
reason: the network is the most expensive module, and between phrases there is nothing
for it to do. EQ before compression means corrective cuts
(rumble, mud) don't drive the compressor. Drive last so saturation reacts to the
already-controlled dynamics, which is the usual vocal-chain choice. Module
reordering is on the roadmap for users who want saturation before compression.

## The Drive module (`src/dsp/Saturator.*`)

Called "Color" before the rework; the code keeps `sat`, `kModColor`, the `color.*` keys
and the `presets/color` folder so old settings and presets load unchanged.

```
 up-sample ─ LR4 split ─┬─ band 1: drive ─ style kernel ─ auto gain ─ tone ─ mix ─ level ─┐
 (off/2x/4x)            ├─ band 2: ...                                                    ├─ sum ─ global mix ─ output ─ down-sample ─ DC blocker
                        └─ band n                                                         ┘        (dry = phase-matched band sum)
```

- **Styles** (`SatStyle`, 27, numbers are stored in presets: append only). A style is a
  kernel: a memoryless shaper plus, for most new styles, a few one-pole or state-variable
  filters around it (amp voicing, tape emphasis/de-emphasis, band-limiting, supply sag,
  sample-and-hold, a ring-modulator carrier). `satStyleInfo()` holds name, family, what
  DRIVE does and the relative CPU cost; the UI builds its picker from that table.
- **Smoothing**: every value glides (15 ms) and is ramped per sample inside a block. A
  style change runs the old and the new kernel side by side for 20 ms and crossfades. The
  auto gain glides in dB at the drive's pace, so turning DRIVE doesn't bump the level.
  Crossover moves glide. A change of band count or oversampling fades out (4 ms),
  switches and fades back in. `reset()` (wake-up after the gate was closed) snaps
  everything to its target, so there is no ramp from stale values.
- **Feedback**: the kernel's output goes through a clamp, a 7 kHz lowpass and a delay of
  one period of FB PITCH back into the drive stage. The amount is divided by the style's
  maximum small-signal gain, so the loop gain stays below 1: it rings, it cannot
  oscillate by itself or run away (`drive_tests`: a burst has died away 1.3 s later with
  feedback and drive at maximum, for every style).
- **Dynamics**: the band's own peak level (3 ms attack, 120 ms release) moves the drive,
  0.75 dB per dB at full setting, around a -24 dBFS pivot.
- **Modulation**: one LFO (sine, triangle, square, random) and one envelope follower of
  the module's input, both computed once per block (~1500 times a second), with per-band
  depths to drive (+-18 dB), tone, mix and level (+-12 dB). Measured cost: ~0.02 % of a core.
- **Auto gain**: the real kernel is run (at 48 kHz, 4 x 256 samples) on a voice-like tone
  limited to the band, whenever style, drive, bias or the band's edges change.
- **Safety**: non-finite or huge input samples are replaced before they reach a filter,
  the output is limited to +-16 (the chain's soft clip follows), denormals are flushed.
- **CPU**: `Saturator::costEstimate()` models the relative cost of every band, the
  oversampling filters and the modulation; the UI splits the measured module load with it
  (and shows an estimate while the module is off or asleep). `drive_tests --bench`
  prints the measurements the model was fitted to.

## Code layout

```
src/dsp/      gibdsp      Pure C++20 DSP, no OS dependencies. Used by every host.
src/engine/   gibengine   SharedState: params (seqlock), telemetry atomics, scope rings.
                          Plain-old-data so it can live in a cross-process file mapping.
src/host/     WASAPI capture → chain → render host (standalone app).
src/ui/       Dear ImGui + Direct3D 11 UI.
tests/        Offline DSP tests and the CPU benchmark.
```

## Hosts

The same `VoiceChain` runs in several hosts:

| Host | Status | How apps get the processed mic | Added latency |
|---|---|---|---|
| Standalone WASAPI (`gibAudio.exe`) | **now** | Send output to a virtual input (Voicemeeter VAIO / VB-Cable); apps pick that device | capture period + render buffer (~10–20 ms) |
| APO (`gibAudioApo.dll`) | **now** | Installed on the mic endpoint like Equalizer APO; every app sees the processed mic directly | ~0 (runs inside the audio engine's own buffer) |
| Voicemeeter insert | optional | Voicemeeter Remote API audio callback on an input strip | ~0 beyond Voicemeeter's buffer |

### APO (`src/apo`)

- `GibApo` is a COM object implementing `IAudioProcessingObject`, `IAudioProcessingObjectRT`,
  `IAudioProcessingObjectConfiguration` and `IAudioSystemEffects2`. It accepts 32-bit float
  at any rate/channel count (input = output format), processes in place, and writes the
  mono voice to every channel (so the M-Track's "left-only stereo" becomes dual-mono).
- Installed by `gibAudioApoSetup.exe` (elevated) into the capture endpoint's `FxProperties`.
  On mics the default slot is **EFX** (endpoint effect): Windows runs stream effects (SFX/MFX)
  only for default and communications streams, and voice apps such as Discord open the mic in
  **raw** mode, which skips them. An endpoint effect runs for every stream, once per device.
  After installing, the tool opens the mic and checks `apo.log` that the effect started; if the
  driver ignores EFX it moves gibAudio to SFX (one instance per recording app, the slot
  Equalizer APO uses). `update` moves mics installed in SFX by older versions. Playback
  devices use SFX. It backs up the previous values and restarts
  `Audiosrv`. The DLL is copied to `%ProgramFiles%\gibAudio` because `audiodg.exe` runs as
  LocalService and can't read user drives.
- UI link: the APO creates the named section `Global\gibAudio.<endpoint-guid>`
  (`Local\` when it lacks `SeCreateGlobalPrivilege`, e.g. in tests) that holds the whole
  `SharedState`, with a DACL letting authenticated users map it. The UI opens it, writes
  params through the seqlock and reads telemetry. If several instances run (a mic in SFX),
  one "owner" publishes telemetry, and another takes over
  if the owner goes quiet for 0.5 s.
- Persistence: the UI saves `%ProgramData%\gibAudio\endpoints\<guid>.ini`; the APO loads it
  when it creates a fresh section, so the mic is processed from boot without the UI.
- `audiodg` creates APOs through COM aggregation (an outer unknown), so `GibApo`
  implements a non-delegating IUnknown.
- `APOProcess` is real-time safe: no allocation, no locks. Silent buffers stay silent
  (flag passthrough) while the chain is idle.
- `tests/apo_host_test.cpp` drives the DLL exactly like the audio engine does, with no
  install needed.
- Caveat: apps that open the mic in **exclusive** mode, or through kernel streaming
  (e.g. Voicemeeter's KS driver type), bypass APOs. Use WDM/MME in Voicemeeter.

## Threading and data flow

```
 UI thread                       Audio thread (MMCSS "Pro Audio")
 ─────────                       ──────────────────────────────
 edits VoiceParams ──seqlock──▶  reads params once per block if version changed
 heartbeat (ms tick) ────────▶  analysis enabled only if heartbeat < 1 s old
 reads scope rings  ◀─────────  pushes pre/post mono samples (FFT is done in UI)
 reads history ring ◀─────────  per 32-sample sub-block: levels, gate gain, GR
 reads load atomics ◀─────────  per-module CPU time as % of the real-time budget
```

Nothing on the audio thread locks, allocates, logs or does I/O.

## Output EQ (Peace replacement), later

A separate multichannel `OutputChain` (per-channel EQ, channel routing/swaps,
preamp, delay, crossfeed) hosted by an APO on render endpoints, with a
Peace-style UI. It may optionally import existing Equalizer APO `config.txt`
files.

## VST hosting, later

VSTs must **not** run inside `audiodg.exe` (crash risk, no UI in session 0, copy
protection). The plan: the UI process hosts plugins in a sandboxed helper; the APO
ships blocks to it over shared memory with one block of added latency, and falls
back to dry if the helper misses a deadline.
