// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "../Common.h"
#if defined (__APPLE__)
 #include "MacDecode.h"
#else
 #include "MfDecode.h"
#endif

namespace oto
{
// Video files: only the sound is taken. The audio stream is decoded (Windows Media Foundation / AVFoundation) and handed on as a 24 bit WAV in memory,
// so the rest of the plugin (analysis, project data) sees an ordinary WAV file.
inline const char* videoExtensions() { return "mp4;m4v;mov;mkv;webm;avi;wmv;asf;3gp;mpg;mpeg;ts;m2ts;m4a"; }
inline const char* audioExtensions() { return "wav;aif;aiff;flac;mp3;ogg"; }
inline juce::String sampleFileFilter()
{
    return juce::String ("*.") + juce::String (audioExtensions()).replace (";", ";*.")
         + ";*." + juce::String (videoExtensions()).replace (";", ";*.");
}
inline bool isVideoFile (const juce::File& f) { return f.hasFileExtension (videoExtensions()); }
inline bool isSampleFile (const juce::File& f) { return f.hasFileExtension (audioExtensions()) || isVideoFile (f); }

inline bool extractVideoAudio (const juce::File& file, juce::MemoryBlock& wav)
{
    constexpr int kMaxFrames = 12000000;      // the same limit the sample decoder has
    std::vector<std::vector<float>> ch;
    double sr = 0.0;
#if defined (__APPLE__)
    if (! decodeAudioMac (file.getFullPathName().toStdString(), ch, sr, kMaxFrames) || ch.empty()) return false;
#else
    if (! decodeAudioMf (std::wstring (file.getFullPathName().toWideCharPointer()), ch, sr, kMaxFrames) || ch.empty()) return false;
#endif

    const int numCh = (int) ch.size();
    const size_t frames = ch[0].size();
    const uint32_t dataBytes = (uint32_t) (frames * (size_t) numCh * 3);
    wav.setSize ((size_t) 44 + dataBytes);
    auto* p = static_cast<uint8_t*> (wav.getData());
    auto put32 = [&] (size_t o, uint32_t v) { for (int i = 0; i < 4; ++i) p[o + (size_t) i] = (uint8_t) (v >> (8 * i)); };
    auto put16 = [&] (size_t o, uint16_t v) { p[o] = (uint8_t) v; p[o + 1] = (uint8_t) (v >> 8); };
    std::memcpy (p, "RIFF", 4); put32 (4, 36 + dataBytes); std::memcpy (p + 8, "WAVE", 4);
    std::memcpy (p + 12, "fmt ", 4); put32 (16, 16); put16 (20, 1); put16 (22, (uint16_t) numCh);
    put32 (24, (uint32_t) std::lround (sr)); put32 (28, (uint32_t) std::lround (sr) * (uint32_t) numCh * 3);
    put16 (32, (uint16_t) (numCh * 3)); put16 (34, 24);
    std::memcpy (p + 36, "data", 4); put32 (40, dataBytes);

    size_t o = 44;
    for (size_t i = 0; i < frames; ++i)
        for (int c = 0; c < numCh; ++c)
        {
            const float x = juce::jlimit (-1.f, 1.f, ch[(size_t) c][i]);
            const int32_t v = (int32_t) std::lround (x * 8388607.f);
            p[o++] = (uint8_t) v; p[o++] = (uint8_t) (v >> 8); p[o++] = (uint8_t) (v >> 16);
        }
    return true;
}

// The bytes of a sample file: audio files as they are, video files as the WAV of their sound
inline bool loadSampleFileData (const juce::File& f, juce::MemoryBlock& mb)
{
    if (isVideoFile (f)) return extractVideoAudio (f, mb) && mb.getSize() > 44;
    return f.loadFileAsData (mb);
}
}
