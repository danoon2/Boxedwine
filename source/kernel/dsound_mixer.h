/*
 *  Copyright (C) 2012-2026  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#ifndef BOXEDWINE_DSOUND_MIXER_H
#define BOXEDWINE_DSOUND_MIXER_H

#if defined(__SSE__) || defined(_M_X64) || defined(_M_IX86)
#include <xmmintrin.h>
#endif

// Private i386 prctl extension. See wine11_dsound_host_mixer.patch.
// One request covers one voice for one mixer period. Never retain guest
// addresses across calls, or write any output until the whole request succeeds.
namespace DSoundMixer {
constexpr U32 option = 0x42574131; // BWA1
constexpr U32 convert = 1, mix = 2;
constexpr U32 taps = 64, phases = 128;
constexpr U32 maxFrames = 4096, maxInput = 8192;

struct Request {
    U32 operation, frames, channels, sampleBytes;
    U32 source, length, offset, looping;
    U32 committed, committedFrames;
    U32 numerator, denominator, phase, coefficients;
    U32 destination;
    float left, right;
};
static_assert(sizeof(Request) == 17 * 4, "i386 audio ABI");

inline bool readable(KMemory* memory, U32 address, U32 bytes) {
    return address && bytes <= 0xffffffffu - address && memory->canRead(address, bytes);
}

// The committed prefix is a snapshot of samples the app can already
// overwrite. It advances the ring position just like ordinary input.
inline bool readSamples(KMemory* memory, const Request& r, U32 count, U8* samples) {
    const U32 stride = r.channels * r.sampleBytes;
    if (!r.length || r.offset >= r.length || r.offset % stride || r.length % stride ||
        !r.source || r.length > 0xffffffffu - r.source) {
        return false;
    }
    U32 copied = std::min(r.committedFrames, count) * stride;
    if (copied) {
        if (!readable(memory, r.committed, copied)) {
            return false;
        }
        memory->memcpy(samples, r.committed, copied);
    }
    U32 remaining = count * stride - copied;
    U64 position = (U64)r.offset + copied;
    if (r.looping) {
        position %= r.length;
    }
    while (remaining && position < r.length) {
        U32 bytes = std::min(remaining, r.length - (U32)position);
        if (!readable(memory, r.source + (U32)position, bytes)) {
            return false;
        }
        memory->memcpy(samples + copied, r.source + (U32)position, bytes);
        copied += bytes;
        remaining -= bytes;
        if (!r.looping) {
            break;
        }
        position = 0;
    }
    if (remaining) {
        memset(samples + copied, r.sampleBytes == 1 ? 128 : 0, remaining);
    }
    return true;
}

inline float decode(const U8* sample, U32 bytes) {
    if (bytes == 1) {
        return ((int)*sample - 128) * (1.0f / 128);
    }
    if (bytes == 2) {
        S16 value;
        memcpy(&value, sample, sizeof(value));
        return value * (1.0f / 32768);
    }
    float value;
    memcpy(&value, sample, sizeof(value));
    return value;
}

// Wine 11 uses 32.32 positions with two low bits cleared so that
// interpolation between the 128 FIR phases is exact in single precision.
// Match Wine's SSE reduction order, including the adjacent-pair final sum.
inline void resample(const Request& r, const float* fir, U32 count, const float* input, float* output) {
    const bool down = r.numerator > r.denominator;
    const U64 unit = (U64)1 << 32;
    const U64 step = down ? unit * r.denominator / r.numerator : unit * r.numerator / r.denominator;
    const U64 start = down ? unit + step - 1 - (r.phase * step + r.denominator - 1) / r.denominator
                           : unit * r.phase / r.denominator;
    const float gain = (float)r.denominator / r.numerator;
    U64 pos = start & ~3ull;
    const U32 iterations = down ? count : r.frames;
    for (U32 i = 0; i < iterations; ++i, pos += step & ~3ull) {
        const U32 frame = (U32)(pos >> 32);
        const U32 row = (~(U32)pos >> 25);
        const float* a = fir + row * taps;
        const float* b = a + taps;
        const float fraction = ((U32)pos & 0x1ffffff) * (1.0f / 33554432);
        if (down) {
            // The scatter can start before frame zero or run past the end.
            if (frame >= r.frames + taps) {
                break;
            }
            const float weight = (1.0f - 1.0f / 8388608) - fraction;
            const float sample = input[i] * gain;
            const float lo = sample * (1.0f - weight), hi = sample * weight;
            const U32 first = frame < taps ? taps - frame : 0;
            const U32 end = std::min(taps, r.frames + taps - frame);
            for (U32 j = first; j < end; ++j) {
                output[frame + j - taps] += a[j] * lo + b[j] * hi;
            }
        } else {
            float sums[4] = {};
#if defined(__SSE__) || defined(_M_X64) || defined(_M_IX86)
            // MSVC does not vectorize the four dependent accumulations.
            __m128 acc = _mm_setzero_ps();
            const __m128 lo = _mm_set1_ps(fraction), hi = _mm_set1_ps(1.0f - fraction);
            for (U32 j = 0; j < taps; j += 4) {
                __m128 weights = _mm_add_ps(_mm_mul_ps(lo, _mm_loadu_ps(a + j)),
                    _mm_mul_ps(hi, _mm_loadu_ps(b + j)));
                acc = _mm_add_ps(acc, _mm_mul_ps(weights, _mm_loadu_ps(input + frame + j)));
            }
            _mm_storeu_ps(sums, acc);
#else
            for (U32 j = 0; j < taps; j += 4) {
                for (U32 lane = 0; lane < 4; ++lane) {
                    U32 k = j + lane;
                    sums[lane] += (a[k] * fraction + b[k] * (1.0f - fraction)) * input[frame + k];
                }
            }
#endif
            output[i] = (sums[0] + sums[1]) + (sums[2] + sums[3]);
        }
    }
}

inline U32 process(KMemory* memory, U32 address) {
    if (!address) {
        return 0; // capability probe
    }
    Request r;
    if (!readable(memory, address, sizeof(r))) {
        return -K_EFAULT;
    }
    memory->memcpy(&r, address, sizeof(r));
    if ((r.operation != convert && r.operation != mix) || !r.frames || r.frames > maxFrames ||
        (r.channels != 1 && r.channels != 2) || (r.sampleBytes != 1 && r.sampleBytes != 2 && r.sampleBytes != 4) ||
        !r.numerator || !r.denominator || r.phase >= r.denominator) {
        return -K_EINVAL;
    }

    const bool filter = r.numerator != r.denominator;
    U64 required = r.frames;
    if (filter) {
        const U64 last = r.phase + (U64)(r.frames - 1) * r.numerator;
        required = std::max(last / r.denominator + taps, (last + (U64)taps * r.numerator) / r.denominator);
    }
    if (required > maxInput) {
        return -K_EINVAL;
    }
    const U32 count = (U32)required;
    const U32 bytes = r.frames * 2 * sizeof(float);
    const U32 tableBytes = (phases + 1) * taps * sizeof(float);
    if (!readable(memory, r.destination, bytes) || !memory->canWrite(r.destination, bytes) ||
        (filter && !readable(memory, r.coefficients, tableBytes))) {
        return -K_EFAULT;
    }

    // Per-thread scratch keeps the audio callback independent of guest locks.
    struct Scratch {
        U8 pcm[maxInput * 8];
        float fir[(phases + 1) * taps], input[maxInput], filtered[maxFrames], result[2 * maxFrames];
    };
    static thread_local std::unique_ptr<Scratch> storage;
    if (!storage) {
        storage.reset(new Scratch);
    }
    Scratch& scratch = *storage;
    if (!readSamples(memory, r, count, scratch.pcm)) {
        return -K_EFAULT;
    }
    if (filter) {
        memory->memcpy(scratch.fir, r.coefficients, tableBytes);
    }
    if (r.operation == mix) {
        memory->memcpy(scratch.result, r.destination, bytes);
    }
    for (U32 channel = 0; channel < 2; ++channel) {
        if (channel < r.channels) {
            for (U32 i = 0; i < count; ++i) {
                scratch.input[i] = decode(scratch.pcm + (i * r.channels + channel) * r.sampleBytes, r.sampleBytes);
            }
            if (filter) {
                memset(scratch.filtered, 0, r.frames * sizeof(float));
                resample(r, scratch.fir, count, scratch.input, scratch.filtered);
            }
        }
        const float* voice = filter ? scratch.filtered : scratch.input;
        const float gain = channel ? r.right : r.left;
        for (U32 i = 0; i < r.frames; ++i) {
            float& sample = scratch.result[i * 2 + channel];
            if (r.operation == mix) {
                sample += voice[i] * gain;
            } else {
                sample = voice[i];
            }
        }
    }
    memory->memcpy(r.destination, scratch.result, bytes);
    return 0;
}
}
#endif
