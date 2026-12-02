/* SPDX-License-Identifier: BSD-3-Clause */

#include "AsioPcm.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace asio {
    SampleFormat GetSampleFormat(ASIOSampleType type) {
        switch (type) {
            case ASIOSTInt16LSB:
                return { 2, 16, false, false };
            case ASIOSTInt24LSB:
                return { 3, 24, false, false };
            case ASIOSTInt32LSB:
                return { 4, 32, false, false };
            case ASIOSTInt32LSB16:
                return { 4, 16, false, false };
            case ASIOSTInt32LSB18:
                return { 4, 18, false, false };
            case ASIOSTInt32LSB20:
                return { 4, 20, false, false };
            case ASIOSTInt32LSB24:
                return { 4, 24, false, false };
            case ASIOSTFloat32LSB:
                return { 4, 32, true, false };
            case ASIOSTFloat64LSB:
                return { 8, 64, true, false };
            case ASIOSTInt16MSB:
                return { 2, 16, false, true };
            case ASIOSTInt24MSB:
                return { 3, 24, false, true };
            case ASIOSTInt32MSB:
                return { 4, 32, false, true };
            case ASIOSTInt32MSB16:
                return { 4, 16, false, true };
            case ASIOSTInt32MSB18:
                return { 4, 18, false, true };
            case ASIOSTInt32MSB20:
                return { 4, 20, false, true };
            case ASIOSTInt32MSB24:
                return { 4, 24, false, true };
            case ASIOSTFloat32MSB:
                return { 4, 32, true, true };
            case ASIOSTFloat64MSB:
                return { 8, 64, true, true };
            default:
                return {};
        }
    }

    void WriteChannel(uint8_t* target, const float* source, size_t frames, unsigned stride, float gain,
        SampleFormat format) noexcept
    {
        const auto scale = format.floating ? 1.0 : static_cast<double>(uint64_t { 1 } << (format.bits - 1));
        for (size_t frame = 0; frame < frames; ++frame) {
            const auto sample = source[frame * stride] * gain;
            uint64_t encoded;
            if (format.floating) {
                encoded = format.bytes == 4 ? std::bit_cast<uint32_t>(sample)
                                            : std::bit_cast<uint64_t>(static_cast<double>(sample));
            }
            else {
                const double finite = std::isnan(sample) ? 0.0 : sample;
                const auto integer = std::clamp(finite * scale, -scale, scale - 1);
                encoded = static_cast<uint64_t>(static_cast<int64_t>(integer));
            }
            for (unsigned byte = 0; byte < format.bytes; ++byte) {
                const auto shift = format.bigEndian ? format.bytes - byte - 1 : byte;
                *target++ = static_cast<uint8_t>(encoded >> (8 * shift));
            }
        }
    }
}
