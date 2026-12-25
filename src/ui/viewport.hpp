#pragma once

#include "ui/geometry.hpp"

namespace playtube::ui {

struct Viewport {
    Size size{1920, 1080};
    float scale = 1;
    Insets safe;
    bool touch = false;
    bool portrait() const { return size.height > size.width; }
};

const Viewport& viewport();
void setViewport(const Viewport& value);

}  // namespace playtube::ui
