# gibAudio preset format

Presets are plain-text `key = value` files using exactly the parameter keys that
`src/engine/ParamsIO.cpp` writes (`serializeParams`). Lines starting with `#` or `;`
and `[section]` lines are ignored. Unknown keys are ignored by the loader, but the
test suite rejects them, so use only real keys.

## Location

```
presets/<category>/<Preset Name>.ini       factory presets (shipped next to gibAudio.exe)
%APPDATA%\gibAudio\presets\<category>\     user presets (saved from the UI)
```

Categories: `chain`, `gate`, `eq`, `comp`, `color`, `output`.
(No `input` presets: channel selection depends on the user's hardware.)

## Header keys (required)

```
preset.name = Warm Podcast
preset.category = chain
preset.description = One or two sentences: what it's for and what it does. Shown in the UI.
preset.tags = podcast, deep voice, broadcast
preset.author = gibAudio
```

## Which parameter keys a preset may contain

| Category | Allowed key prefixes | Never include |
|---|---|---|
| chain | `gate.` `eq.` `comp.` `color.` `output.` | `input.*`, `ai.*`, `bypass` |
| gate | `gate.` | |
| eq | `eq.` | |
| comp | `comp.` | |
| color | `color.` | |
| output | `output.` | |

## Load semantics

- **Module preset**: the module is first reset to its default
  (`defaultVoiceParams()`), then the preset's keys are applied. Omitted keys mean
  "default", so a preset only needs the keys it changes, but writing the important
  ones explicitly is clearer.
- **Chain preset**: every module except Input and AI Denoise is reset to default, then the
  keys are applied. AI Denoise (on/off, strength) is the user's choice, not part of a sound.
- `denoise.*` keys (the learned-profile Denoise module, removed in favour of AI Denoise) are
  ignored. In settings files, `denoise.on = 1` with a learned profile turns AI Denoise on once.
- `color.bandN.*` for N > `color.bands` and disabled EQ bands are allowed (ignored by the DSP).
- The Drive module (called Color before its rework) keeps the `color` category, folder and
  `color.*` keys. `color.bandN.style` is a number that never changes meaning:
  0 Tube Warm, 1 Tape Clean, 2 Tube Drive, 3 Soft Clip, 4 Hard Clip, 5 Foldback, 6 Tube Glow,
  7 Tube Sputter, 8 Tape Mellow, 9 Tape Worn, 10 Iron Soft, 11 Iron Heavy, 12 Amp Edge,
  13 Amp Crunch, 14 Amp Hot, 15 Fuzz Box, 16 Knee Clip, 17 Half Wave, 18 Octave Up,
  19 Air Exciter, 20 Bit Crush, 21 Rate Crush, 22 Radio, 23 Telephone, 24 Megaphone,
  25 Torn Speaker, 26 Robot Ring. Per band there are also `tone`, `dynamics` (-1..1),
  `feedback` (0..1), `fbfreq` (Hz) and the modulation depths `lfo.drive|tone|mix|level` and
  `env.drive|tone|mix|level` (-1..1); for the module `color.lfo.rate` (Hz), `color.lfo.shape`
  (0 sine, 1 triangle, 2 square, 3 random), `color.env.attack` and `color.env.release` (ms).
  A band that is off passes clean and ignores its level; to turn a band down without
  processing it, leave it on with `mix = 0`.
- `drive_tests` renders every `presets/color` file on the test voice and fails if the
  loudness moves by more than +2 / -3 dB or the output gets near clipping.
