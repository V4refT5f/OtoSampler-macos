// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <string>
#include <vector>

namespace oto
{
// Decodes the first audio stream of a media file (video container or audio file) with AVFoundation on macOS.
// out: one vector per channel (1 or 2), float samples. Returns false when the file cannot be read or has no audio stream.
// At most maxFrames sample frames are read.
bool decodeAudioMac (const std::string& utf8Path, std::vector<std::vector<float>>& out, double& sampleRate, int maxFrames);
}
