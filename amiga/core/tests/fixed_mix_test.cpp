// Checks and times the one-pass audio mixer (openrct2-ui/audio/FixedMix.h).
//   g++ -std=c++20 -O2 -I src/openrct2-ui/audio amiga/core/tests/fixed_mix_test.cpp -o fixed_mix_test
//   ./fixed_mix_test          compare with a floating-point reference
//   ./fixed_mix_test 2000     and time that many 2048-frame channels against the separate passes it replaces
#include "FixedMix.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace OpenRCT2::Audio;

static int16_t swapped(int16_t v)
{
    const auto u = static_cast<uint16_t>(v);
    return static_cast<int16_t>((u << 8) | (u >> 8));
}

// The general path's passes: resample, pan, fade, and a byte-wise saturating mix.
static void separatePasses(std::vector<int16_t>& dst, const std::vector<int16_t>& src, int frames, uint32_t step)
{
    static std::vector<int16_t> channel, fx;
    channel = src;
    fx.resize(frames * 2);
    uint32_t pos = 0;
    for (int i = 0; i < frames; i++, pos += step)
        for (int c = 0; c < 2; c++)
        {
            const int s1 = channel[(pos >> 16) * 2 + c], s2 = channel[(pos >> 16) * 2 + 2 + c];
            fx[i * 2 + c] = static_cast<int16_t>(std::clamp(s1 + (((s2 - s1) * static_cast<int>(pos & 0x7FFF)) >> 16), -32768, 32767));
        }
    int l = 50000, r = 30000;
    for (int i = 0; i < frames * 2; i += 2, l += 1, r -= 1)
    {
        fx[i] = static_cast<int16_t>((fx[i] * (l >> 4)) >> 12);
        fx[i + 1] = static_cast<int16_t>((fx[i + 1] * (r >> 4)) >> 12);
    }
    auto* d = reinterpret_cast<uint8_t*>(dst.data());
    const auto* s = reinterpret_cast<const uint8_t*>(fx.data());
    for (int i = 0; i + 1 < frames * 4; i += 2)
    {
        const int v = std::clamp(
            static_cast<int16_t>((d[i] << 8) | d[i + 1]) + static_cast<int16_t>((s[i] << 8) | s[i + 1]) * 100 / 128, -32768, 32767);
        d[i] = static_cast<uint8_t>(v >> 8);
        d[i + 1] = static_cast<uint8_t>(v);
    }
}

int main(int argc, char** argv)
{
    std::mt19937 rng(1);
    int worst = 0;
    for (int test = 0; test < 4000; test++)
    {
        const bool stereo = rng() & 1, swap = rng() & 1;
        const uint32_t step = test % 4 == 0 ? 0x10000 : 0x4000 + rng() % 0x40000;
        const int frames = 1 + rng() % 2048;
        const int need = static_cast<int>((static_cast<uint64_t>(step) * frames + 0xFFFF) >> 16) + 1;
        const int have = rng() % 3 == 0 ? rng() % need : need; // now and then the sound ends in this buffer
        const int channels = stereo ? 2 : 1;
        std::vector<int16_t> src(have * channels); // no spare room: the address sanitizer sees any overrun
        for (auto& v : src)
            v = static_cast<int16_t>(rng() % 8 == 0 ? (rng() & 1 ? 32767 : -32768) : rng());
        std::vector<int16_t> dst(frames * 2), before;
        for (auto& v : dst)
            v = static_cast<int16_t>(rng());
        before = dst;
        const FixedMix::Gain left{ static_cast<int>(rng() % 16385), static_cast<int>(rng() % 16385) },
            right{ static_cast<int>(rng() % 16385), static_cast<int>(rng() % 16385) };
        auto stored = src;
        if (swap)
            for (auto& v : stored)
                v = swapped(v);
        FixedMix::mixChannel(dst.data(), frames, stored.data(), have, stereo, swap, step, left, right);
        const bool interpolate = step != 0x10000;
        int used = 0;
        for (int i = 0; i < frames; i++)
        {
            const uint64_t pos = static_cast<uint64_t>(step) * i;
            if (static_cast<int>(pos >> 16) + (interpolate ? 1 : 0) >= have)
                break;
            used++;
        }
        for (int i = 0; i < frames; i++)
            for (int c = 0; c < 2; c++)
            {
                double expected = before[i * 2 + c];
                if (i < used)
                {
                    const uint64_t pos = static_cast<uint64_t>(step) * i;
                    const auto at = [&](int k) { return static_cast<double>(src[k * channels + (stereo ? c : 0)]); };
                    const int k = static_cast<int>(pos >> 16);
                    double v = at(k);
                    if (interpolate)
                        v += (at(k + 1) - v) * (pos & 0xFFFF) / 65536.0;
                    const auto& g = c == 0 ? left : right;
                    v *= (g.from + static_cast<double>(g.to - g.from) * i / used) / FixedMix::kUnity;
                    expected = std::clamp(expected + v, -32768.0, 32767.0);
                }
                worst = std::max(worst, static_cast<int>(std::ceil(std::fabs(expected - dst[i * 2 + c]))));
            }
    }
    std::printf("fixed mix: largest difference from the reference %d of 32768\n", worst);
    if (worst > 8)
        return 1;

    const int loops = argc > 1 ? std::atoi(argv[1]) : 0;
    if (loops > 0)
    {
        const int frames = 2048;
        for (const uint32_t step : { 0x10000u, 0x14000u })
        {
            const int need = static_cast<int>((static_cast<uint64_t>(step) * frames) >> 16) + 2;
            std::vector<int16_t> src(need * 2), dst(frames * 2);
            for (auto& v : src)
                v = static_cast<int16_t>(rng());
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < loops; i++)
                separatePasses(dst, src, frames, step);
            const auto t1 = std::chrono::steady_clock::now();
            for (int i = 0; i < loops; i++)
                FixedMix::mixChannel(dst.data(), frames, src.data(), need, true, false, step, { 12000, 9000 }, { 7000, 8000 });
            const auto t2 = std::chrono::steady_clock::now();
            const auto us = [&](auto d) { return static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(d).count()) / loops; };
            std::printf("speed %.2f: separate passes %.0f us, one pass %.0f us per channel and buffer\n", step / 65536.0, us(t1 - t0), us(t2 - t1));
        }
    }
    return 0;
}
