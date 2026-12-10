# GibAudio preset format

Presets are plain-text `key = value` files using exactly the parameter keys that
`src/engine/ParamsIO.cpp` writes (`serializeParams`). Lines starting with `#` or `;`
and `[section]` lines are ignored. Unknown keys are ignored by the loader, but the
test suite rejects them, so use only real keys.

## Location

```
presets/<category>/<Preset Name>.ini       factory presets (shipped next to GibAudio.exe)
%APPDATA%\GibAudio\presets\<category>\     user presets (saved from the UI)
```

Categories: `chain`, `denoise`, `gate`, `eq`, `comp`, `color`, `output`.
(No `input` presets: channel selection depends on the user's hardware.)

## Header keys (required)

```
preset.name = Warm Podcast
preset.category = chain
preset.description = One or two sentences: what it's for and what it does. Shown in the UI.
preset.tags = podcast, deep voice, broadcast
preset.author = GibAudio
```

## Which parameter keys a preset may contain

| Category | Allowed key prefixes | Never include |
|---|---|---|
| chain | `denoise.` `gate.` `eq.` `comp.` `color.` `output.` | `input.*`, `bypass`, `denoise.learned`, `denoise.floorN` |
| denoise | `denoise.` | `denoise.learned`, `denoise.floorN` |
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
- **Chain preset**: every module except Input is reset to default, the user's learned
  denoise profile (`denoise.learned`, `denoise.floorN`) is kept, then the keys are applied.
- `color.bandN.*` for N > `color.bands` and disabled EQ bands are allowed (ignored by the DSP).
