#include "ui/viewport.hpp"

namespace playtube::ui {

namespace {
Viewport gViewport;
}  // namespace

const Viewport& viewport() { return gViewport; }

void setViewport(const Viewport& value) { gViewport = value; }

}  // namespace playtube::ui
