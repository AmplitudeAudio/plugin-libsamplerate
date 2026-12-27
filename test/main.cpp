// Copyright (c) 2026-present Sparky Studios. All rights reserved.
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

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <new>

#include <src/Resampler.h>

using namespace SparkyStudios::Audio::Amplitude;

namespace
{
    std::atomic<bool> gCountAllocations = false;
    std::atomic<int> gAllocations = 0;
    int gFailures = 0;

    void Expect(bool condition, const char* what, double ratio = 0.0)
    {
        if (condition)
            return;

        ++gFailures;
        std::cerr << "[KO] " << what;
        if (ratio != 0.0)
            std::cerr << " (ratio " << ratio << ")";
        std::cerr << std::endl;
    }

    std::vector<AmReal32> Tone(AmSize frames, double frequency, double rate)
    {
        std::vector<AmReal32> tone(frames);
        for (AmSize i = 0; i < frames; ++i)
            tone[i] = static_cast<AmReal32>(0.5 * std::sin(2.0 * AM_PI * frequency * static_cast<double>(i) / rate));
        return tone;
    }

    struct Stream
    {
        LibsamplerateResamplerInstance resampler;
        const std::vector<AmReal32>& source;
        AmUInt64 position = 0;
        bool ok = true;

        // Pulls frames like the engine does: gives what the resampler asks for, then offers again what it did not consume.
        std::vector<AmReal32> Pull(AmUInt64 total, AmUInt64 block)
        {
            std::vector<AmReal32> result;
            while (result.size() < total && ok)
            {
                const AmUInt64 want = std::min<AmUInt64>(block, total - result.size());
                const AmUInt64 needed = resampler.GetInputFramesNeeded(want);

                AudioBuffer in(needed, 1);
                for (AmUInt64 i = 0; i < needed; ++i)
                    in[0][i] = position + i < source.size() ? source[position + i] : 0.0f;

                AudioBuffer out(want, 1);
                AmUInt64 inFrames = needed;
                AmUInt64 outFrames = want;
                ok = resampler.Process(in, inFrames, out, outFrames) && outFrames == want && inFrames <= needed;

                position += inFrames;
                for (AmUInt64 i = 0; i < outFrames; ++i)
                    result.push_back(out[0][i]);
            }

            return result;
        }
    };

    double Difference(const std::vector<AmReal32>& a, const std::vector<AmReal32>& b, AmSize offset = 0)
    {
        double worst = a.size() < b.size() + offset ? 1.0 : 0.0;
        for (AmSize i = 0; i < b.size() && i + offset < a.size(); ++i)
            worst = std::max(worst, static_cast<double>(std::abs(a[i + offset] - b[i])));
        return worst;
    }

    void TestTone()
    {
        for (const double ratio : { 44100.0 / 48000.0, 1.0, 2.0, 0.5, 6.0, 0.01 })
        {
            const auto source = Tone(static_cast<AmSize>(16384 * ratio) + 4096, 0.01 / ratio, 1.0);
            Stream stream{ .source = source };
            stream.resampler.Initialize(1, 48000, 48000);
            stream.resampler.SetRatio(ratio);

            // Upsampled a lot, the tone is above what the source can hold.
            if (0.01 / ratio >= 0.5)
                continue;

            const auto output = stream.Pull(16384, 512);
            const auto expected = Tone(16384, 0.01, 1.0);

            // The source starts and stops abruptly: only the middle is a plain tone.
            double worst = 0.0;
            for (AmSize i = 4096; i < 12288; ++i)
                worst = std::max(worst, static_cast<double>(std::abs(output[i] - expected[i])));
            Expect(stream.ok && worst < 1e-3, "a tone keeps its pitch, its level and its timing", ratio);
        }
    }

    void TestSplitInvariance()
    {
        for (const double ratio : { 44100.0 / 48000.0, 48000.0 / 44100.0, 22050.0 / 48000.0, 2.0, 1.0 })
        {
            const auto source = Tone(32768, 997.0, 44100.0);
            Stream reference{ .source = source };
            reference.resampler.Initialize(1, 48000, 48000);
            reference.resampler.SetRatio(ratio);
            const auto expected = reference.Pull(8192, 8192);

            for (const AmUInt64 block : { 1, 7, 256, 1023 })
            {
                Stream stream{ .source = source };
                stream.resampler.Initialize(1, 48000, 48000);
                stream.resampler.SetRatio(ratio);
                const auto actual = stream.Pull(8192, block);
                Expect(stream.ok && actual.size() == 8192 && Difference(expected, actual) < 1e-6, "blocks of any size sound the same", ratio);
                Expect(stream.position == reference.position, "blocks of any size consume the same input", ratio);
            }
        }
    }

    void TestInputNeededIsMinimal()
    {
        for (const double ratio : { 0.1, 0.9, 1.0, 1.5, 3.3 })
        {
            const auto source = Tone(16384, 440.0, 48000.0);
            Stream stream{ .source = source };
            stream.resampler.Initialize(1, 48000, 48000);
            stream.resampler.SetRatio(ratio);
            stream.Pull(777, 100);

            const AmUInt64 needed = stream.resampler.GetInputFramesNeeded(64) - 1;
            AudioBuffer in(needed, 1);
            for (AmUInt64 i = 0; i < needed; ++i)
                in[0][i] = source[stream.position + i];
            AudioBuffer out(64, 1);
            AmUInt64 inFrames = needed;
            AmUInt64 outFrames = 64;
            Expect(stream.resampler.Process(in, inFrames, out, outFrames) && outFrames < 64, "one frame less is not enough", ratio);
        }
    }

    void TestPrimedHistory()
    {
        const auto source = Tone(16384, 1234.0, 48000.0);
        for (const double ratio : { 1.0, 2.0, 0.5 })
        {
            constexpr AmUInt64 kSeek = 4000;
            constexpr AmUInt64 kHistory = 1024;
            const auto offset = static_cast<AmUInt64>(kSeek / ratio);

            Stream reference{ .source = source };
            reference.resampler.Initialize(1, 48000, 48000);
            reference.resampler.SetRatio(ratio);
            const auto expected = reference.Pull(offset + 512, 256);

            Stream seeked{ .source = source, .position = kSeek };
            seeked.resampler.Initialize(1, 48000, 48000);
            seeked.resampler.SetRatio(ratio);
            AudioBuffer history(kHistory, 1);
            for (AmUInt64 i = 0; i < kHistory; ++i)
                history[0][i] = source[kSeek - kHistory + i];
            seeked.resampler.PrimeHistory(history, kHistory);
            const auto actual = seeked.Pull(512, 256);

            Expect(seeked.ok && Difference(expected, actual, offset) < 1e-5, "a seek continues the signal", ratio);
        }
    }

    void TestRamps()
    {
        constexpr double kRamps[][2] = { { 0.5, 2.0 }, { 2.0, 0.5 }, { 0.75, 1.25 } };
        const auto source = Tone(32768, 997.0, 48000.0);

        for (const auto& ramp : kRamps)
        {
            Stream reference{ .source = source };
            reference.resampler.Initialize(1, 48000, 48000);
            reference.resampler.SetRatioRamp(ramp[0], ramp[1], 1024);
            const auto expected = reference.Pull(1024, 1024);
            const double mean = 1024 * 0.5 * (ramp[0] + ramp[1]);
            Expect(reference.ok && std::abs(static_cast<double>(reference.position) - mean) <= 1.0, "a ramp consumes its mean", ramp[1]);

            Stream split{ .source = source };
            split.resampler.Initialize(1, 48000, 48000);
            split.resampler.SetRatioRamp(ramp[0], ramp[1], 1024);
            Expect(Difference(expected, split.Pull(1024, 100)) < 1e-6, "a ramp can be split", ramp[1]);
        }

        // A 1 kHz tone at 0.5 moves by at most this much between two frames.
        const auto tone = Tone(48000 * 2, 1000.0, 48000.0);
        const double maxStep = 2.0 * AM_PI * 1000.0 * 0.5 * 2.0 / 48000.0;
        Stream stream{ .source = tone };
        stream.resampler.Initialize(1, 48000, 48000);

        std::vector<AmReal32> output;
        double last = 1.0;
        for (const double ratio : { 0.5, 0.7, 0.999, 1.0, 1.001, 1.3, 2.0, 1.6, 1.0, 0.8 })
        {
            stream.resampler.SetRatio(ratio);
            const auto constant = stream.Pull(200, 64);
            stream.resampler.SetRatioRamp(ratio, last, 64);
            const auto glide = stream.Pull(64, 64);
            output.insert(output.end(), constant.begin(), constant.end());
            output.insert(output.end(), glide.begin(), glide.end());
            last = ratio;
        }

        double worst = 0.0;
        for (AmSize i = 1; i < output.size(); ++i)
            worst = std::max(worst, static_cast<double>(std::abs(output[i] - output[i - 1])));
        Expect(stream.ok && worst <= maxStep * 1.05 + 1e-3, "changing the ratio does not click");
    }

    void TestResetAndChannels()
    {
        const auto source = Tone(16384, 440.0, 48000.0);
        Stream stream{ .source = source };
        stream.resampler.Initialize(1, 44100, 48000);
        const auto first = stream.Pull(2000, 256);
        stream.resampler.Reset();
        stream.position = 0;
        Expect(Difference(first, stream.Pull(2000, 256)) == 0.0, "a reset resampler is like a new one");

        stream.resampler.Initialize(1, 44100, 48000);
        stream.position = 0;
        Expect(Difference(first, stream.Pull(2000, 256)) == 0.0, "a resampler can be initialized again");

        LibsamplerateResamplerInstance stereo;
        stereo.Initialize(2, 44100, 48000);
        const AmUInt64 needed = stereo.GetInputFramesNeeded(2000);
        AudioBuffer in(needed, 2);
        for (AmUInt64 i = 0; i < needed; ++i)
        {
            in[0][i] = source[i];
            in[1][i] = -source[i];
        }
        AudioBuffer out(2000, 2);
        AmUInt64 inFrames = needed;
        AmUInt64 outFrames = 2000;
        Expect(stereo.Process(in, inFrames, out, outFrames) && outFrames == 2000, "stereo is supported");

        double worst = 0.0;
        for (AmUInt64 i = 0; i < outFrames; ++i)
            worst = std::max<double>(worst, std::max(std::abs(out[0][i] - first[i]), std::abs(out[1][i] + first[i])));
        Expect(worst < 1e-6, "channels do not mix");
    }

    void TestAnyRatio()
    {
        LibsamplerateResamplerInstance resampler;
        AudioBuffer in(256, 1);
        AudioBuffer out(4096, 1);
        in.Clear();

        bool ok = true;
        const auto run = [&]
        {
            AmUInt64 inFrames = 256;
            AmUInt64 outFrames = 4096;
            ok &= resampler.Process(in, inFrames, out, outFrames) && inFrames <= 256 && outFrames <= 4096;
        };

        for (AmUInt32 rate = 1; rate <= 4000; rate += 3)
        {
            resampler.Initialize(1, rate, 1000);
            run();
        }

        resampler.Initialize(1, 0, 1000);
        run();

        for (const double ratio : { 0.0, -1.0, 1e9, 1e-9, std::nan(""), static_cast<double>(INFINITY) })
        {
            resampler.SetRatio(ratio);
            run();
        }

        Expect(ok, "any ratio is accepted");

        // The engine buffers two filter lengths, measured at a ratio of 4, plus the input of a block: 64 frames here.
        resampler.SetRatio(4.0);
        const AmUInt64 capacity = 2 * resampler.GetInputFramesNeeded(1) + 4 * 64;
        resampler.SetRatio(1000.0);
        Expect(resampler.GetInputFramesNeeded(1) <= capacity, "a very fast voice still fits in the buffer of the engine");
        Expect(resampler.IsConversionExact(44100, 48000) && !resampler.IsConversionExact(1000000, 1), "approximated ratios are reported");
    }

    void TestProcessNeverAllocates()
    {
        LibsamplerateResamplerInstance resampler;
        resampler.Initialize(2, 44100, 48000);
        AudioBuffer in(8192, 2);
        AudioBuffer out(512, 2);
        AudioBuffer history(1024, 2);
        in.Clear();
        history.Clear();

        gAllocations = 0;
        gCountAllocations = true;
        resampler.PrimeHistory(history, 1024);
        for (int i = 0; i < 20; ++i)
        {
            resampler.SetRatioRamp(0.5 + 0.1 * i, 0.6 + 0.1 * i, 256);
            AmUInt64 inFrames = resampler.GetInputFramesNeeded(512);
            AmUInt64 outFrames = 512;
            resampler.Process(in, inFrames, out, outFrames);
        }
        resampler.Reset();
        gCountAllocations = false;

        Expect(gAllocations == 0, "the audio thread never allocates");
    }
} // namespace

void* operator new(std::size_t size)
{
    if (gCountAllocations)
        ++gAllocations;

    if (void* pointer = std::malloc(size))
        return pointer;

    throw std::bad_alloc();
}

void operator delete(void* pointer) noexcept
{
    std::free(pointer);
}

void operator delete(void* pointer, std::size_t) noexcept
{
    std::free(pointer);
}

int main()
{
    MemoryManager::Initialize();

    TestTone();
    TestSplitInvariance();
    TestInputNeededIsMinimal();
    TestPrimedHistory();
    TestRamps();
    TestResetAndChannels();
    TestAnyRatio();
    TestProcessNeverAllocates();

    std::cout << (gFailures == 0 ? "All the checks passed" : "Some checks failed") << std::endl;

    MemoryManager::Deinitialize();
    return gFailures == 0 ? 0 : 1;
}
