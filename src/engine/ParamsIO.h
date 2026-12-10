// GibAudio - VoiceParams <-> "key = value" text (settings file / presets).
#pragma once
#include "dsp/Params.h"
#include <map>
#include <string>

namespace gib {

std::string serializeParams(const VoiceParams& p);
// Unknown keys are ignored, missing keys keep the values already in `p`.
void deserializeParams(const std::string& text, VoiceParams& p);

// Generic key/value helpers for the rest of the settings file.
std::map<std::string, std::string> parseKeyValues(const std::string& text);

} // namespace gib
