/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#pragma once

#include <cstdint>
#include <cstring>

/**
 * Mixing without a floating point unit: takes one channel's 16-bit samples, changes their speed, applies volume and
 * panning and adds them to the output, all in one pass and with integers only. The mixer's general path does each of
 * those steps over the whole buffer in turn, which on a 68060 costs several times as much.
 */
namespace OpenRCT2::Audio::FixedMix
{
    /** Volumes run from 0 to this. */
    constexpr int32_t kUnity = 1 << 14;

    struct Gain
    {
        int32_t from;
        int32_t to;
    };

    template<bool TSwap>
    inline int32_t load(const int16_t* p)
    {
        auto v = static_cast<uint16_t>(*p);
        if constexpr (TSwap)
            v = static_cast<uint16_t>((v << 8) | (v >> 8));
        return static_cast<int16_t>(v);
    }

    inline void add(int16_t* dst, int32_t v)
    {
        v += *dst;
        if (v != static_cast<int16_t>(v))
            v = v < 0 ? -32768 : 32767;
        *dst = static_cast<int16_t>(v);
    }

    template<bool TSwap, bool TStereo, bool TInterpolate>
    void mix(int16_t* dst, int32_t dstFrames, const int16_t* src, uint32_t step, Gain left, Gain right)
    {
        // The volumes change a little every frame, so a new volume does not click. 14 bits of fraction below kUnity.
        int32_t l = left.from << 14;
        int32_t r = right.from << 14;
        const int32_t dl = ((left.to - left.from) << 14) / dstFrames;
        const int32_t dr = ((right.to - right.from) << 14) / dstFrames;
        uint32_t frac = 0;
        for (int32_t i = 0; i < dstFrames; i++)
        {
            int32_t a = load<TSwap>(src);
            int32_t b = TStereo ? load<TSwap>(src + 1) : a;
            if constexpr (TInterpolate)
            {
                // 15 bits of fraction, so that the largest step between two samples still fits
                const int32_t f = static_cast<int32_t>(frac >> 1);
                if constexpr (TStereo)
                {
                    a += ((load<TSwap>(src + 2) - a) * f) >> 15;
                    b += ((load<TSwap>(src + 3) - b) * f) >> 15;
                }
                else
                {
                    a += ((load<TSwap>(src + 1) - a) * f) >> 15;
                    b = a;
                }
                frac += step;
                src += (frac >> 16) * (TStereo ? 2 : 1);
                frac &= 0xFFFF;
            }
            else
            {
                src += TStereo ? 2 : 1;
            }
            add(dst, (a * (l >> 14)) >> 14);
            add(dst + 1, (b * (r >> 14)) >> 14);
            dst += 2;
            l += dl;
            r += dr;
        }
    }

    /**
     * Adds srcFrames frames of 16-bit samples to dstFrames frames of 16-bit stereo output.
     * step is the source frames per output frame in 16.16 fixed point. Stops early if the source runs out.
     */
    inline void mixChannel(
        int16_t* dst, int32_t dstFrames, const void* source, int32_t srcFrames, bool stereo, bool swapBytes, uint32_t step,
        Gain left, Gain right)
    {
        const auto* src = static_cast<const int16_t*>(source);
        const bool interpolate = step != 0x10000;
        if (step == 0 || srcFrames < (interpolate ? 2 : 1))
            return;
        // Interpolating reads one frame beyond the position, so the last position must be before the last frame.
        const uint64_t usable = interpolate ? ((static_cast<uint64_t>(srcFrames - 1) << 16) + step - 1) / step
                                            : static_cast<uint64_t>(srcFrames);
        if (usable < static_cast<uint64_t>(dstFrames))
            dstFrames = static_cast<int32_t>(usable);
        if (dstFrames <= 0)
            return;
        using Mixer = void (*)(int16_t*, int32_t, const int16_t*, uint32_t, Gain, Gain);
        static constexpr Mixer kMixers[8] = {
            mix<false, false, false>, mix<false, false, true>, mix<false, true, false>, mix<false, true, true>,
            mix<true, false, false>,  mix<true, false, true>,  mix<true, true, false>,  mix<true, true, true>,
        };
        kMixers[(swapBytes ? 4 : 0) + (stereo ? 2 : 0) + (interpolate ? 1 : 0)](dst, dstFrames, src, step, left, right);
    }
} // namespace OpenRCT2::Audio::FixedMix
