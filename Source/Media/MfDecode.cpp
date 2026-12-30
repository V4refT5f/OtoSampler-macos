// SPDX-License-Identifier: AGPL-3.0-only
#include "MfDecode.h"

#if defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <mfapi.h>
 #include <mfidl.h>
 #include <mfreadwrite.h>
 #include <mferror.h>
 #include <algorithm>
 #include <cstdint>

 #pragma comment (lib, "mfplat.lib")
 #pragma comment (lib, "mfreadwrite.lib")
 #pragma comment (lib, "mfuuid.lib")
 #pragma comment (lib, "ole32.lib")

namespace oto
{
namespace
{
template <class T>
struct Com
{
    T* p = nullptr;
    Com() = default;
    Com (const Com&) = delete;
    Com& operator= (const Com&) = delete;
    ~Com() { if (p != nullptr) p->Release(); }
    T* operator->() const { return p; }
};

bool readFormat (IMFSourceReader* reader, UINT32& channels, UINT32& rate)
{
    Com<IMFMediaType> cur;
    if (FAILED (reader->GetCurrentMediaType ((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, &cur.p)) || cur.p == nullptr) return false;
    channels = 0; rate = 0;
    cur->GetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, &channels);
    cur->GetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
    return channels > 0 && rate > 0;
}

bool readAll (const std::wstring& path, std::vector<std::vector<float>>& out, double& sampleRate, int maxFrames)
{
    Com<IMFSourceReader> reader;
    if (FAILED (MFCreateSourceReaderFromURL (path.c_str(), nullptr, &reader.p)) || reader.p == nullptr) return false;

    // only the first audio stream is decoded: the video stream is not touched
    reader->SetStreamSelection ((DWORD) MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED (reader->SetStreamSelection ((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE))) return false;

    Com<IMFMediaType> want;
    if (FAILED (MFCreateMediaType (&want.p))) return false;
    want->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    want->SetGUID (MF_MT_SUBTYPE, MFAudioFormat_Float);       // 32 bit float, the channels and the rate of the stream stay as they are
    if (FAILED (reader->SetCurrentMediaType ((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, want.p))) return false;

    UINT32 channels = 0, rate = 0;
    if (! readFormat (reader.p, channels, rate)) return false;
    sampleRate = (double) rate;
    const int outCh = (int) std::min<UINT32> (2, channels);
    out.assign ((size_t) outCh, std::vector<float>());

    while ((int) out[0].size() < maxFrames)
    {
        DWORD streamIndex = 0, flags = 0;
        LONGLONG stamp = 0;
        Com<IMFSample> sample;
        if (FAILED (reader->ReadSample ((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &streamIndex, &flags, &stamp, &sample.p))) break;
        if ((flags & MF_SOURCE_READERF_ERROR) != 0 || (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) { if (sample.p == nullptr) break; }
        if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0)
        {
            UINT32 ch2 = 0, rate2 = 0;
            if (readFormat (reader.p, ch2, rate2) && ch2 == channels) rate = rate2;   // (the channel layout is kept as it was)
        }
        if (sample.p != nullptr)
        {
            Com<IMFMediaBuffer> buffer;
            if (SUCCEEDED (sample->ConvertToContiguousBuffer (&buffer.p)) && buffer.p != nullptr)
            {
                BYTE* data = nullptr;
                DWORD maxLen = 0, curLen = 0;
                if (SUCCEEDED (buffer->Lock (&data, &maxLen, &curLen)) && data != nullptr)
                {
                    const float* f = reinterpret_cast<const float*> (data);
                    const size_t frames = (size_t) curLen / (sizeof (float) * (size_t) channels);
                    for (size_t i = 0; i < frames && (int) out[0].size() < maxFrames; ++i)
                        for (int c = 0; c < outCh; ++c)
                            out[(size_t) c].push_back (f[i * channels + (size_t) c]);
                    buffer->Unlock();
                }
            }
        }
        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0 || (flags & MF_SOURCE_READERF_ERROR) != 0) break;
    }
    sampleRate = (double) rate;
    return ! out.empty() && ! out[0].empty();
}
}

bool decodeAudioMf (const std::wstring& path, std::vector<std::vector<float>>& out, double& sampleRate, int maxFrames)
{
    out.clear();
    sampleRate = 0.0;
    // The host normally set COM up already (possibly in another mode, which is fine): only undo what was done here
    const HRESULT hrCo = CoInitializeEx (nullptr, COINIT_MULTITHREADED);
    const bool coInit = SUCCEEDED (hrCo);
    bool ok = false;
    if (SUCCEEDED (MFStartup (MF_VERSION, MFSTARTUP_LITE)))
    {
        ok = readAll (path, out, sampleRate, maxFrames);
        MFShutdown();
    }
    if (coInit) CoUninitialize();
    if (! ok) out.clear();
    return ok;
}
}
#else
namespace oto
{
bool decodeAudioMf (const std::wstring&, std::vector<std::vector<float>>& out, double& sampleRate, int)
{
    out.clear();
    sampleRate = 0.0;
    return false;
}
}
#endif
