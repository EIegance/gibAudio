# gibAudio architecture

gibAudio is a low-latency, low-overhead real-time voice processor for Windows.
It sits between your microphone and every app that uses it (Discord, OBS, games),
and later also on your speaker/headphone output (replacing Equalizer APO + Peace).

## Design goals

1. **Latency**: the DSP adds 0 samples of latency except the optional
   oversampling in the Color module (~0.65 ms at 2x / ~0.8 ms at 4x, 48 kHz).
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
 Color ── 1–6 bands (Linkwitz-Riley 4th-order, allpass-compensated), per-band style,
  │        drive, bias, mix; Off/2x/4x halfband FIR oversampling; auto-gain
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
(rumble, mud) don't drive the compressor. Color last so saturation reacts to the
already-controlled dynamics, which is the usual vocal-chain choice. Module
reordering is on the roadmap for users who want saturation before compression.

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
  The default slot is **SFX** (stream effect, one instance per recording app, the
  slot Equalizer APO uses). EFX was not honored by the USB Audio class driver in testing. It backs up the previous values and restarts
  `Audiosrv`. The DLL is copied to `%ProgramFiles%\gibAudio` because `audiodg.exe` runs as
  LocalService and can't read user drives.
- UI link: the APO creates the named section `Global\gibAudio.<endpoint-guid>`
  (`Local\` when it lacks `SeCreateGlobalPrivilege`, e.g. in tests) that holds the whole
  `SharedState`, with a DACL letting authenticated users map it. The UI opens it, writes
  params through the seqlock and reads telemetry. If several instances run (SFX mode),
  one "owner" publishes telemetry and handles noise learning, and another takes over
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
