#pragma once

#include <cursespp/ColorCell.h>
#include <cursespp/Window.h>

#include <span>
#include <vector>

namespace cursespp {
    class RawOutputWindow final : public Window {
    public:
        RawOutputWindow();
        ~RawOutputWindow() override;

        static size_t GetRawPanelCount() noexcept;

        /* copy one complete row-major image. the panel can be exposed again
        between draws, even if another window was the only one to change. */
        void Draw(std::span<const ColorCell> cells);
        std::span<const ColorCell> GetCells() const { return this->cells; }
        short GetBackground() const;

    protected:
        void OnRedraw() override;
        void Destroy() override;

    private:
        std::vector<ColorCell> cells;
    };
}
