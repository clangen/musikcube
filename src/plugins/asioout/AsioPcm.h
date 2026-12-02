/* SPDX-License-Identifier: BSD-3-Clause */

#pragma once

#include <asiosys.h>
#include <asio.h>

#include <cstddef>
#include <cstdint>

namespace asio {
    struct SampleFormat {
        unsigned bytes;
        unsigned bits;
        bool floating;
        bool bigEndian;
    };

    SampleFormat GetSampleFormat(ASIOSampleType type);
    void WriteChannel(uint8_t* target, const float* source, size_t frames, unsigned stride, float gain,
        SampleFormat format) noexcept;
}
