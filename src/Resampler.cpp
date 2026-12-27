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

#include <algorithm>
#include <cmath>

#include <Resampler.h>

namespace SparkyStudios::Audio::Amplitude
{
    namespace
    {
        // The range libsamplerate accepts.
        constexpr AmReal64 kMaxRatio = 256.0;
        constexpr AmReal64 kMinRatio = 1.0 / kMaxRatio;

        // The filter reaches further as the ratio grows. Above this one, a block may need more input than what the engine buffers for a
        // voice, which would then stop.
        constexpr AmReal64 kMaxVoiceRatio = 9.0;

        // How far the filter of SRC_SINC_BEST_QUALITY reaches at a ratio of 1 or less is 142.9 frames. It is an internal value of
        // libsamplerate: rounding it up is safe, as the converters then keep a few more frames than they need.
        constexpr AmReal64 kFilterReach = 144.0;

        // The history is only useful as far as the filter reaches. It covers ratios up to this one.
        constexpr AmReal64 kMaxHistoryRatio = 4.0;

        AmUInt64 GetReach(AmReal64 converterRatio)
        {
            return static_cast<AmUInt64>(std::ceil(kFilterReach / AM_MIN(converterRatio, 1.0))) + 2;
        }

        AmReal64 Sanitize(AmReal64 ratio)
        {
            if (!std::isfinite(ratio) || ratio <= 0.0)
                return 1.0;

            return std::clamp(ratio, kMinRatio, kMaxRatio);
        }
    } // namespace

    void LibsamplerateResamplerInstance::Cursor::Advance(AmReal64 converterRatio)
    {
        // Same operations as libsamplerate, in the same order, to land on the same frame after any number of steps.
        const AmReal64 position = fraction + 1.0 / converterRatio;
        fraction = position - static_cast<AmReal64>(std::lrint(position));
        if (fraction < 0.0)
            fraction += 1.0;

        frame += static_cast<AmUInt64>(std::lrint(position - fraction));
    }

    LibsamplerateResamplerInstance::~LibsamplerateResamplerInstance()
    {
        LibsamplerateResamplerInstance::Clear();
    }

    void LibsamplerateResamplerInstance::Initialize(AmUInt16 channelCount, AmUInt32 sampleRateIn, AmUInt32 sampleRateOut)
    {
        // The converters are large: keep them when the instance is initialized again.
        if (_converters.size() != channelCount)
        {
            Clear();

            for (AmUInt16 c = 0; c < channelCount; ++c)
            {
                int error = 0;
                SRC_STATE* converter = src_new(SRC_SINC_BEST_QUALITY, 1, &error);
                if (converter == nullptr)
                {
                    amLogError("Unable to create a libsamplerate converter: %s.", src_strerror(error));
                    Clear();
                    return;
                }

                _converters.push_back(converter);
            }

            const AmUInt64 history = GetReach(1.0 / kMaxHistoryRatio);
            _history = AudioBuffer(history, channelCount);
            _discarded.resize(history);
            _outputs.resize(channelCount);
        }

        _sampleRateIn = sampleRateIn;
        _sampleRateOut = sampleRateOut;

        Reset();
        _rampStart = _rampEnd = Sanitize(static_cast<AmReal64>(sampleRateIn) / static_cast<AmReal64>(sampleRateOut));
        _rampFrames = 0;
        _rampPosition = 0;
    }

    bool LibsamplerateResamplerInstance::Process(
        const AudioBuffer& input, AmUInt64& inputFrames, AudioBuffer& output, AmUInt64& outputFrames)
    {
        AMPLITUDE_ASSERT(input.GetChannelCount() == _converters.size());
        AMPLITUDE_ASSERT(output.GetChannelCount() == _converters.size());

        const AmUInt64 available = AM_MIN(inputFrames, static_cast<AmUInt64>(input.GetFrameCount()));
        const AmUInt64 wanted = AM_MIN(outputFrames, static_cast<AmUInt64>(output.GetFrameCount()));

        inputFrames = 0;
        outputFrames = 0;

        if (_converters.empty())
            return false;

        for (AmSize c = 0; c < _outputs.size(); ++c)
            _outputs[c] = output[c].begin();

        AmUInt64 produced = 0;
        while (produced < wanted)
        {
            // Without a ramp, all the frames share the same ratio and are converted at once.
            const bool ramping = _rampStart != _rampEnd && _rampPosition < _rampFrames;
            const AmReal64 ratio = ConverterRatioAt(_rampPosition);
            const AmUInt64 reach = GetReach(ratio);

            Cursor cursor = _cursor;
            AmUInt64 frames = 0;
            AmUInt64 end = 0;
            while (produced + frames < wanted && cursor.frame + reach <= available)
            {
                end = cursor.frame + reach;
                cursor.Advance(ratio);
                ++frames;

                if (ramping)
                    break;
            }

            if (frames == 0)
                break;

            if (_historyFrames > 0 && !ConsumeHistory(input))
                return false;

            if (!Convert(input, end, _outputs.data(), produced, frames, ratio))
                return false;

            _cursor = cursor;
            _rampPosition += frames;
            produced += frames;
        }

        // The engine offers the frames after the position of the next output again.
        inputFrames = _cursor.frame;
        outputFrames = produced;

        _read -= AM_MIN(_read, _cursor.frame);
        _cursor.frame = 0;

        return true;
    }

    void LibsamplerateResamplerInstance::SetRatio(AmReal64 inputPerOutput)
    {
        SetRatioRamp(inputPerOutput, inputPerOutput, 0);
    }

    void LibsamplerateResamplerInstance::SetRatioRamp(AmReal64 inputPerOutputStart, AmReal64 inputPerOutputEnd, AmUInt64 outputFrames)
    {
        _rampEnd = AM_MIN(Sanitize(inputPerOutputEnd), kMaxVoiceRatio);
        _rampStart = outputFrames == 0 ? _rampEnd : AM_MIN(Sanitize(inputPerOutputStart), kMaxVoiceRatio);
        _rampFrames = outputFrames;
        _rampPosition = 0;
    }

    bool LibsamplerateResamplerInstance::IsConversionExact(AmUInt32 sampleRateIn, AmUInt32 sampleRateOut) const
    {
        const AmReal64 ratio = static_cast<AmReal64>(sampleRateIn) / static_cast<AmReal64>(sampleRateOut);
        return ratio == Sanitize(ratio);
    }

    AmUInt64 LibsamplerateResamplerInstance::GetInputFramesNeeded(AmUInt64 outputFrameCount) const
    {
        Cursor cursor = _cursor;
        AmUInt64 needed = 0;

        for (AmUInt64 i = 0; i < outputFrameCount; ++i)
        {
            const AmReal64 ratio = ConverterRatioAt(_rampPosition + i);
            needed = AM_MAX(needed, cursor.frame + GetReach(ratio));
            cursor.Advance(ratio);
        }

        return needed;
    }

    void LibsamplerateResamplerInstance::Reset()
    {
        for (SRC_STATE* converter : _converters)
            src_reset(converter);

        _cursor = Cursor();
        _read = 0;
        _historyFrames = 0;
    }

    void LibsamplerateResamplerInstance::PrimeHistory(const AudioBuffer& input, AmUInt64 frames)
    {
        AMPLITUDE_ASSERT(input.GetChannelCount() == _converters.size());

        // The converters need the frames that follow to read these ones: Process() gives them both.
        _historyFrames = AM_MIN(frames, static_cast<AmUInt64>(_history.GetFrameCount()));
        for (AmSize c = 0; c < _converters.size(); ++c)
            std::copy_n(input[c].begin() + (frames - _historyFrames), _historyFrames, _history[c].begin());
    }

    void LibsamplerateResamplerInstance::Clear()
    {
        for (SRC_STATE* converter : _converters)
            src_delete(converter);

        _converters.clear();
        _outputs.clear();
        _cursor = Cursor();
        _read = 0;
        _historyFrames = 0;
    }

    AmReal64 LibsamplerateResamplerInstance::ConverterRatioAt(AmUInt64 position) const
    {
        if (_rampStart == _rampEnd || position >= _rampFrames)
            return 1.0 / _rampEnd;

        // Each frame takes the ramp at its own midpoint, so the steps sum to exactly the mean of the two ends.
        const AmReal64 u = (static_cast<AmReal64>(position) + 0.5) / static_cast<AmReal64>(_rampFrames);
        return 1.0 / (_rampStart + (_rampEnd - _rampStart) * u);
    }

    bool LibsamplerateResamplerInstance::Convert(
        const AudioBuffer& input, AmUInt64 end, AmReal32* const* output, AmUInt64 offset, AmUInt64 frames, AmReal64 ratio)
    {
        AmUInt64 used = 0;

        for (AmSize c = 0; c < _converters.size(); ++c)
        {
            SRC_DATA data = {};
            data.data_in = input[c].begin() + _read;
            data.input_frames = static_cast<long>(end > _read ? end - _read : 0);
            data.data_out = output[c] + offset;
            data.output_frames = static_cast<long>(frames);
            data.src_ratio = ratio;

            // Otherwise libsamplerate glides from the previous ratio across the call.
            if (src_set_ratio(_converters[c], ratio) != 0 || src_process(_converters[c], &data) != 0)
                return false;

            if (data.output_frames_gen != static_cast<long>(frames))
                return false;

            used = static_cast<AmUInt64>(data.input_frames_used);
        }

        _read += used;
        return true;
    }

    bool LibsamplerateResamplerInstance::ConsumeHistory(const AudioBuffer& input)
    {
        // At a ratio of 1, each output moves the converters one frame forward: they end up on the first frame of the input, with
        // the history behind them.
        const AmUInt64 frames = _historyFrames;
        const AmUInt64 ahead = GetReach(1.0) - 1;
        _historyFrames = 0;

        AmUInt64 used = 0;
        for (AmSize c = 0; c < _converters.size(); ++c)
        {
            if (src_set_ratio(_converters[c], 1.0) != 0)
                return false;

            const AmReal32* parts[] = { _history[c].begin(), input[c].begin() };
            const AmUInt64 sizes[] = { frames, ahead };

            AmUInt64 produced = 0;
            used = 0;
            for (AmSize part = 0; part < 2; ++part)
            {
                AmUInt64 consumed = 0;
                while (consumed < sizes[part])
                {
                    SRC_DATA data = {};
                    data.data_in = parts[part] + consumed;
                    data.input_frames = static_cast<long>(sizes[part] - consumed);
                    data.data_out = _discarded.data() + produced;
                    data.output_frames = static_cast<long>(frames - produced);
                    data.src_ratio = 1.0;

                    if (src_process(_converters[c], &data) != 0)
                        return false;

                    if (data.input_frames_used == 0 && data.output_frames_gen == 0)
                        break;

                    consumed += static_cast<AmUInt64>(data.input_frames_used);
                    produced += static_cast<AmUInt64>(data.output_frames_gen);
                }

                used += consumed;
            }

            if (produced != frames)
                return false;
        }

        _read = used - frames;
        return true;
    }

    std::shared_ptr<ResamplerInstance> LibsamplerateResampler::CreateInstance()
    {
        return AmSharedPtr<LibsamplerateResamplerInstance, eMemoryPoolKind_Filtering>::Make();
    }
} // namespace SparkyStudios::Audio::Amplitude
