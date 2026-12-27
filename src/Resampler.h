// Copyright (c) 2024-present Sparky Studios. All rights reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#pragma once

#ifndef _AM_PLUGIN_LIBSAMPLERATE_RESAMPLER_H
#define _AM_PLUGIN_LIBSAMPLERATE_RESAMPLER_H

#include <vector>

#include <SparkyStudios/Audio/Amplitude/Amplitude.h>

#include <samplerate.h>

namespace SparkyStudios::Audio::Amplitude
{
    /**
     * @brief Band-limited interpolation with the best quality converter of libsamplerate, with zero delay.
     *
     * libsamplerate keeps the frames it reads ahead of the output, while the engine expects them to be offered again until the
     * output has passed them. The instance follows the position of the converter to report what the engine expects, and never gives
     * the same frame twice to libsamplerate.
     */
    class LibsamplerateResamplerInstance final : public ResamplerInstance
    {
    public:
        LibsamplerateResamplerInstance() = default;
        ~LibsamplerateResamplerInstance() override;

        LibsamplerateResamplerInstance(const LibsamplerateResamplerInstance&) = delete;
        LibsamplerateResamplerInstance& operator=(const LibsamplerateResamplerInstance&) = delete;

        void Initialize(AmUInt16 channelCount, AmUInt32 sampleRateIn, AmUInt32 sampleRateOut) override;

        bool Process(const AudioBuffer& input, AmUInt64& inputFrames, AudioBuffer& output, AmUInt64& outputFrames) override;

        void SetRatio(AmReal64 inputPerOutput) override;

        void SetRatioRamp(AmReal64 inputPerOutputStart, AmReal64 inputPerOutputEnd, AmUInt64 outputFrames) override;

        [[nodiscard]] bool IsConversionExact(AmUInt32 sampleRateIn, AmUInt32 sampleRateOut) const override;

        [[nodiscard]] AmUInt32 GetSampleRateIn() const override
        {
            return _sampleRateIn;
        }

        [[nodiscard]] AmUInt32 GetSampleRateOut() const override
        {
            return _sampleRateOut;
        }

        [[nodiscard]] AmUInt16 GetChannelCount() const override
        {
            return static_cast<AmUInt16>(_converters.size());
        }

        [[nodiscard]] AmUInt64 GetInputFramesNeeded(AmUInt64 outputFrameCount) const override;

        [[nodiscard]] AmUInt64 GetLatency() const override
        {
            return 0;
        }

        void Reset() override;

        void PrimeHistory(const AudioBuffer& input, AmUInt64 frames) override;

        void Clear() override;

    private:
        /// Where the converter reads, relative to the first frame of the next input.
        struct Cursor
        {
            AmUInt64 frame = 0;
            AmReal64 fraction = 0.0;

            void Advance(AmReal64 converterRatio);
        };

        /// The ratio given to libsamplerate, in output per input frames, for the output frame at @p position in the ramp.
        [[nodiscard]] AmReal64 ConverterRatioAt(AmUInt64 position) const;

        /// Runs every converter at a constant ratio, over the input frames up to @p end.
        bool Convert(const AudioBuffer& input, AmUInt64 end, AmReal32* const* output, AmUInt64 offset, AmUInt64 frames, AmReal64 ratio);

        /// Makes the converters read the frames given to PrimeHistory().
        bool ConsumeHistory(const AudioBuffer& input);

        std::vector<SRC_STATE*> _converters;
        std::vector<AmReal32*> _outputs;

        AudioBuffer _history;
        AmUInt64 _historyFrames = 0;
        std::vector<AmReal32> _discarded;

        Cursor _cursor;

        /// How many frames of the next input the converters have already read.
        AmUInt64 _read = 0;

        AmReal64 _rampStart = 1.0;
        AmReal64 _rampEnd = 1.0;
        AmUInt64 _rampFrames = 0;
        AmUInt64 _rampPosition = 0;

        AmUInt32 _sampleRateIn = 0;
        AmUInt32 _sampleRateOut = 0;
    };

    class LibsamplerateResampler final : public Resampler
    {
    public:
        LibsamplerateResampler()
            : Resampler("libsamplerate")
        {}

        std::shared_ptr<ResamplerInstance> CreateInstance() override;
    };
} // namespace SparkyStudios::Audio::Amplitude

#endif // _AM_PLUGIN_LIBSAMPLERATE_RESAMPLER_H
