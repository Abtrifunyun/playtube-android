#pragma once

#include <nanovg.h>

#include <algorithm>
#include <functional>
#include <utility>

#include "ui/icon_button.hpp"
#include "ui/view.hpp"

namespace playtube::app {

class TouchPause : public ui::View {
public:
    explicit TouchPause(std::function<void()> onPress) {
        width = ui::SizeSpec::fixed(kSize);
        height = ui::SizeSpec::fixed(kSize);
        focusable = true;
        drawsOwnFocus = true;
        visible = false;
        name = "touch-pause";
        bind(platform::Action::Confirm, "", [press = std::move(onPress)] {
            if (press) {
                press();
            }
            return true;
        });
    }

    void setPaused(bool paused) {
        if (paused_ != paused) {
            paused_ = paused;
            markDirty();
        }
    }

    void draw(NVGcontext* vg) const override {
        nvgBeginPath(vg);
        nvgCircle(vg, frame.width / 2, frame.height / 2, std::min(frame.width, frame.height) / 2);
        nvgFillColor(vg, nvgRGBA(0x00, 0x00, 0x00, 0x66));
        nvgFill(vg);
        nvgSave(vg);
        nvgTranslate(vg, (frame.width - kIcon) / 2, (frame.height - kIcon) / 2);
        ui::drawIconShape(vg, paused_ ? ui::Icon::Play : ui::Icon::Pause, kIcon, 5,
                          ui::Color{0xFF, 0xFF, 0xFF, 0xC8});
        nvgRestore(vg);
    }

private:
    static constexpr float kSize = 176;
    static constexpr float kIcon = 84;
    bool paused_ = false;
};

}  // namespace playtube::app
