// gibAudio - import Peace (.peace) and Equalizer APO (config.txt / peace.txt) EQ settings
// into PlaybackParams.
//
// Equalizer APO semantics follow its source (filters/BiQuadFilterFactory.cpp, BiQuadFilter.cpp,
// BiQuad.cpp, CopyFilter*.cpp, ChannelFilter*.cpp, PreampFilterFactory.cpp, IncludeFilterFactory.cpp,
// GraphicEQFilterFactory.cpp, helpers/GainIterator.cpp), so an imported config measures the same
// as Equalizer APO itself. What cannot be represented is skipped or approximated with a warning.
#pragma once
#include "dsp/Playback.h"
#include <string>
#include <utility>
#include <vector>

namespace gib {

struct EqImportResult {
    PlaybackParams params;              // ready to apply
    std::string name;                   // suggested preset name (file stem)
    std::vector<std::string> warnings;  // human-readable: unsupported lines/filters skipped, bands truncated, ...
    std::string description;            // Peace [General] Description, if any
};

// Detects the format from the content: .peace (INI with [General]/[Frequencies]...) or EAPO config text.
// Include: lines cannot be resolved without a file path and are reported as warnings.
bool importEqText(const std::string& text, EqImportResult& out, std::string* error = nullptr);
// Format by extension (.peace) or content; follows Include: relative to the including file, depth-limited.
bool importEqFile(const std::wstring& path, EqImportResult& out, std::string* error = nullptr);

// Format-specific entry points. baseFile: path of the config, used to resolve Include: (empty = don't).
bool importEqualizerApo(const std::string& configText, EqImportResult& out, std::string* error = nullptr,
                        const std::wstring& baseFile = std::wstring());
bool importPeace(const std::string& peaceIniText, EqImportResult& out, std::string* error = nullptr);
bool looksLikePeace(const std::string& text);

// Approximates an Equalizer APO GraphicEQ curve (nodes = {Hz, dB}; dB interpolated linearly over
// log frequency, constant outside the nodes) with up to maxBands peak bands plus a gain offset.
// Returns the max deviation (dB, 20 Hz - 20 kHz) of the fit.
struct GraphicEqFit {
    std::vector<PbBand> bands;
    float offsetDb = 0.0f;
    double maxErrDb = 0.0;
};
GraphicEqFit fitGraphicEq(const std::vector<std::pair<double, double>>& nodes, int maxBands, double fs = 48000.0);
double graphicEqGainDb(const std::vector<std::pair<double, double>>& sortedNodes, double f);

} // namespace gib
