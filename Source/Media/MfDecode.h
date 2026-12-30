// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <string>
#include <vector>

namespace oto
{
// Decodes the first audio stream of a media file (video container or audio file) with the Windows Media Foundation.
// out: one vector per channel (1 or 2, more channels are dropped), float samples. Returns false when the file cannot be read,
// has no audio stream or the platform has no decoder. At most maxFrames sample frames are read.
// No JUCE code in here: the Windows headers and the JUCE headers do not share a source file.
bool decodeAudioMf (const std::wstring& path, std::vector<std::vector<float>>& out, double& sampleRate, int maxFrames);
}
