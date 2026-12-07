// SPDX-License-Identifier: AGPL-3.0-only
#include "MacDecode.h"

#if defined (__APPLE__)
 #import <AVFoundation/AVFoundation.h>
 #import <CoreMedia/CoreMedia.h>
 #import <Foundation/Foundation.h>
 #include <algorithm>
 #include <cstring>

namespace oto
{
bool decodeAudioMac (const std::string& utf8Path, std::vector<std::vector<float>>& out, double& sampleRate, int maxFrames)
{
    out.clear();
    sampleRate = 0.0;
    if (utf8Path.empty() || maxFrames <= 0) return false;

    @autoreleasepool
    {
        NSString* nsPath = [NSString stringWithUTF8String:utf8Path.c_str()];
        if (nsPath == nil) return false;

        NSURL* url = [NSURL fileURLWithPath:nsPath];
        AVURLAsset* asset = [AVURLAsset URLAssetWithURL:url options:nil];
        if (asset == nil) return false;

        #pragma clang diagnostic push
        #pragma clang diagnostic ignored "-Wdeprecated-declarations"
        NSArray<AVAssetTrack*>* tracks = [asset tracksWithMediaType:AVMediaTypeAudio];
        #pragma clang diagnostic pop
        if (tracks == nil || tracks.count == 0) return false;

        AVAssetTrack* track = tracks[0];
        double targetRate = 44100.0;
        int outCh = 2;

        NSArray* descs = track.formatDescriptions;
        if (descs != nil && descs.count > 0)
        {
            CMAudioFormatDescriptionRef fmt = (__bridge CMAudioFormatDescriptionRef) descs[0];
            const AudioStreamBasicDescription* asbd = CMAudioFormatDescriptionGetStreamBasicDescription (fmt);
            if (asbd != nullptr)
            {
                if (asbd->mSampleRate > 0.0) targetRate = asbd->mSampleRate;
                if (asbd->mChannelsPerFrame == 1) outCh = 1;
            }
        }

        NSError* err = nil;
        AVAssetReader* reader = [[AVAssetReader alloc] initWithAsset:asset error:&err];
        if (reader == nil || err != nil)
        {
           #if ! __has_feature (objc_arc)
            [reader release];
           #endif
            return false;
        }

        NSDictionary* settings = @{
            AVFormatIDKey: @(kAudioFormatLinearPCM),
            AVLinearPCMBitDepthKey: @32,
            AVLinearPCMIsFloatKey: @YES,
            AVLinearPCMIsBigEndianKey: @NO,
            AVLinearPCMIsNonInterleaved: @NO,
            AVSampleRateKey: @(targetRate),
            AVNumberOfChannelsKey: @(outCh)
        };

        AVAssetReaderTrackOutput* output = [[AVAssetReaderTrackOutput alloc] initWithTrack:track outputSettings:settings];
        output.alwaysCopiesSampleData = NO;

        if (! [reader canAddOutput:output])
        {
           #if ! __has_feature (objc_arc)
            [output release];
            [reader release];
           #endif
            return false;
        }

        [reader addOutput:output];
        if (! [reader startReading])
        {
           #if ! __has_feature (objc_arc)
            [output release];
            [reader release];
           #endif
            return false;
        }

        out.assign (static_cast<size_t> (outCh), std::vector<float>());
        std::vector<char> scratch;
        bool formatLocked = false;
        const auto maxFramesSz = static_cast<size_t> (maxFrames);

        while (out[0].size() < maxFramesSz && reader.status == AVAssetReaderStatusReading)
        {
            CMSampleBufferRef sample = [output copyNextSampleBuffer];
            if (sample == nullptr) break;

            if (! formatLocked)
            {
                CMAudioFormatDescriptionRef sfmt = CMSampleBufferGetFormatDescription (sample);
                if (sfmt != nullptr)
                {
                    const AudioStreamBasicDescription* sasbd = CMAudioFormatDescriptionGetStreamBasicDescription (sfmt);
                    if (sasbd != nullptr && sasbd->mSampleRate > 0.0 && sasbd->mChannelsPerFrame > 0)
                    {
                        targetRate = sasbd->mSampleRate;
                        const int actualCh = static_cast<int> (sasbd->mChannelsPerFrame);
                        if (actualCh != outCh && (actualCh == 1 || actualCh == 2))
                        {
                            outCh = actualCh;
                            out.assign (static_cast<size_t> (outCh), std::vector<float>());
                        }
                        formatLocked = true;
                    }
                }
            }

            CMBlockBufferRef block = CMSampleBufferGetDataBuffer (sample);
            if (block != nullptr)
            {
                const size_t totalLen = CMBlockBufferGetDataLength (block);
                const size_t bytesPerFrame = sizeof (float) * static_cast<size_t> (outCh);
                if (totalLen >= bytesPerFrame)
                {
                    const float* f = nullptr;
                    if (CMBlockBufferIsRangeContiguous (block, 0, totalLen))
                    {
                        char* data = nullptr;
                        size_t lenAtOffset = 0;
                        if (CMBlockBufferGetDataPointer (block, 0, &lenAtOffset, nullptr, &data) == kCMBlockBufferNoErr && data != nullptr && lenAtOffset >= totalLen)
                            f = reinterpret_cast<const float*> (data);
                    }
                    if (f == nullptr)
                    {
                        scratch.resize (totalLen);
                        if (CMBlockBufferCopyDataBytes (block, 0, totalLen, scratch.data()) == kCMBlockBufferNoErr)
                            f = reinterpret_cast<const float*> (scratch.data());
                    }
                    if (f != nullptr)
                    {
                        const size_t frames = totalLen / bytesPerFrame;
                        const size_t remain = maxFramesSz - out[0].size();
                        const size_t take = std::min (frames, remain);
                        for (int c = 0; c < outCh; ++c)
                            out[static_cast<size_t> (c)].reserve (out[static_cast<size_t> (c)].size() + take);
                        for (size_t i = 0; i < take; ++i)
                            for (int c = 0; c < outCh; ++c)
                                out[static_cast<size_t> (c)].push_back (f[i * static_cast<size_t> (outCh) + static_cast<size_t> (c)]);
                    }
                }
            }

            CFRelease (sample);
        }

        if (out[0].size() >= maxFramesSz && reader.status == AVAssetReaderStatusReading)
            [reader cancelReading];

        const bool failed = (reader.status == AVAssetReaderStatusFailed);

       #if ! __has_feature (objc_arc)
        [output release];
        [reader release];
       #endif

        if (failed || out.empty() || out[0].empty())
        {
            out.clear();
            sampleRate = 0.0;
            return false;
        }

        sampleRate = targetRate;
        return true;
    }
}
}
#endif
