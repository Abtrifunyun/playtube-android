#pragma once

#include "platform/events.hpp"
#include "ui/geometry.hpp"

struct NVGcontext;

namespace playtube::ui {

class Application;

void handlePointer(Application& app, const platform::Event& event);
bool tickTouch(Application& app, float dtMs);
void cancelTouch();
void drawTouch(NVGcontext* vg, const Application& app);

}  // namespace playtube::ui
