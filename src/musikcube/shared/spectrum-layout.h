#pragma once

/* keep the seven gaps one device pixel wide. split leftover pixels
between the outer margins so every segment has the same height. */
struct SpectrumLayout {
    static constexpr int Rows = 8;

    explicit constexpr SpectrumLayout(int height)
    : rowHeight((height - (Rows - 1)) / Rows)
    , inset((height - Rows * rowHeight - (Rows - 1)) / 2) {}

    constexpr int Offset(int row) const { return this->inset + row * (this->rowHeight + 1); }

    const int rowHeight;
    const int inset;
};
