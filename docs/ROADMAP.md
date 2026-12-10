# gibAudio roadmap

## Phase 1: core + standalone (current)
- [x] Architecture, license (GPL-3.0), build system (CMake + MSVC + Ninja)
- [x] DSP core: Input (mono from L/R/sum), Gate, 8-band EQ, Compressor, Color (1–6 bands), Output
- [x] Gate-first chain with idle skip of downstream modules
- [x] Offline tests + per-module CPU benchmark
- [x] WASAPI standalone host (low-latency shared mode, MMCSS), output to any device (Voicemeeter VAIO / VB-Cable)
- [x] ImGui UI: gate scope with draggable thresholds, EQ with live spectrum + draggable nodes,
      compressor transfer curve + GR history, Color band view with per-band CPU readout
- [x] Factory presets (chain + per-module teaching presets), user presets
- [x] Upward leveler in the compressor (with below-floor push-down), learned-profile spectral denoiser (since replaced by AI Denoise)
- [ ] A/B compare
- [ ] Tray icon, start with Windows, start minimized

## Phase 2: APO (direct mic hook)
- [x] `gibAudioApo.dll` (EFX/SFX/MFX) running the same VoiceChain inside audiodg
- [x] Cross-process SharedState in a Global section + config file under ProgramData
- [ ] Elevated configurator: pick endpoints, install/uninstall, restart the audio service
- [ ] Coexistence with Equalizer APO (don't install on the same endpoint, or chain it)

## Phase 3: more voice tools
- [x] RNNoise AI denoise module (optional, after the gate, sleeps while it is closed, ~30 ms latency)
- [ ] AI denoise "low latency" option (~20 ms, without RNNoise's look-ahead frame)
- [x] Drive (was "Color"): 27 distortion styles in 7 families, per-band tone / dynamics / feedback,
      modulation (LFO + envelope follower → drive, tone, mix, level), click-free changes, CPU shown per band
- [ ] Drive: live display of the LFO / envelope and of each band's modulated drive (needs per-band telemetry)
- [ ] Drive: more modulation targets (crossovers, feedback pitch), a second LFO, tempo-free "wow" delay styles
- [ ] De-esser, limiter
- [ ] Module reordering
- [ ] Magnitude-matched (Vicanek) EQ designs so high bells don't cramp near Nyquist
- [ ] Drift-compensating resampler between capture and render clocks in the standalone host

## Phase 4: output processing (replace Peace / Equalizer APO)
- [ ] Multichannel OutputChain: per-channel EQ, channel swap/routing, preamp, delay, crossfeed
- [ ] APO on render endpoints, per-device profiles, quick-switch from the tray
- [ ] Import Equalizer APO `config.txt` / Peace presets

## Phase 5: plugin hosting
- [ ] VST3 hosting in a sandboxed helper process (VST2 if headers are available)
- [ ] Shared-memory block transport with deadline fallback
