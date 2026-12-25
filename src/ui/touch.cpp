#include "ui/touch.hpp"

#include <nanovg.h>

#include <algorithm>
#include <chrono>
#include <vector>

#include "platform/platform.hpp"
#include "ui/application.hpp"
#include "ui/draw.hpp"
#include "ui/viewport.hpp"

namespace playtube::ui {

namespace {

using platform::Action;
using Clock = std::chrono::steady_clock;

constexpr float kSlop = 14;
constexpr float kLongPressMs = 460;
constexpr float kShowPressMs = 70;
constexpr float kFlashMs = 170;
constexpr float kVelocityWindowMs = 90;

struct Sample {
    Point at;
    Clock::time_point when;
};

struct Gesture {
    bool active = false;
    bool dragging = false;
    bool dead = false;
    bool longFired = false;
    View* hit = nullptr;
    View* root = nullptr;
    View* owner = nullptr;
    View* longOwner = nullptr;
    Point start;
    Point last;
    float heldMs = 0;
    std::vector<Sample> samples;
};

Gesture gGesture;
View* gPinched = nullptr;

struct Flash {
    Rect rect;
    float radius = 0;
    float leftMs = 0;
};
Flash gFlash;

float absolute(float value) { return value < 0 ? -value : value; }

bool alive(const Application& app, const View* view) {
    return view != nullptr && const_cast<Application&>(app).root().containsPointer(view);
}

View* hitTest(View* view, Point point) {
    if (!view->visible || view->opacity <= 0) {
        return nullptr;
    }
    const bool inside = view->absoluteFrame().contains(point);
    if (view->clip && !inside) {
        return nullptr;
    }
    const auto& children = view->children();
    for (auto it = children.rbegin(); it != children.rend(); ++it) {
        if (View* hit = hitTest(it->get(), point)) {
            return hit;
        }
    }
    return inside && (view->touchable || view->canFocus()) ? view : nullptr;
}

bool runBinding(View* view, Action action) {
    std::vector<std::function<bool()>> handlers;
    for (const ActionBinding& binding : view->bindings()) {
        if (binding.action == action) {
            handlers.push_back(binding.handler);
        }
    }
    for (auto& handler : handlers) {
        if (handler && handler()) {
            return true;
        }
    }
    return false;
}

std::vector<View*> chainOf(View* view, const View* root) {
    std::vector<View*> chain;
    for (; view != nullptr; view = view->parent()) {
        chain.push_back(view);
        if (view == root) {
            break;
        }
    }
    return chain;
}

void flash(const View* view) {
    if (view != nullptr && view->canFocus() && !view->quietPress) {
        gFlash = {view->absoluteFrame(), view->cornerRadius, kFlashMs};
    }
}

void begin(Application& app, Point at) {
    Gesture& g = gGesture;
    g = Gesture{};
    g.active = true;
    g.start = g.last = at;
    g.samples.push_back({at, Clock::now()});
    for (View* root : app.touchRoots()) {
        if (View* hit = hitTest(root, at)) {
            g.hit = hit;
            g.root = root;
            break;
        }
    }
    for (View* view : chainOf(g.hit, g.root)) {
        if (view->stopScroll()) {
            g.dead = true;
        }
    }
}

void drag(Application& app, Point at) {
    Gesture& g = gGesture;
    const Point total{at.x - g.start.x, at.y - g.start.y};
    if (!g.dragging && g.owner == nullptr) {
        if (absolute(total.x) < kSlop && absolute(total.y) < kSlop) {
            return;
        }
        if (g.longFired) {
            return;
        }
        const bool horizontal = absolute(total.x) > absolute(total.y);
        g.dragging = true;
        if (alive(app, g.hit)) {
            for (View* view : chainOf(g.hit, g.root)) {
                if (view->acceptsDrag(horizontal, g.start, horizontal ? total.x : total.y)) {
                    g.owner = view;
                    break;
                }
            }
        }
        if (g.owner != nullptr) {
            g.owner->dragStart(g.start);
            g.last = at;
            return;
        }
    }
    if (g.owner != nullptr && alive(app, g.owner)) {
        g.owner->dragMove(at, {at.x - g.last.x, at.y - g.last.y});
    } else {
        g.owner = nullptr;
    }
    g.last = at;
}

Point velocity() {
    const Gesture& g = gGesture;
    if (g.samples.size() < 2) {
        return {};
    }
    const Sample& end = g.samples.back();
    const Sample* from = nullptr;
    for (const Sample& sample : g.samples) {
        const float age = std::chrono::duration<float, std::milli>(end.when - sample.when).count();
        if (age <= kVelocityWindowMs) {
            from = &sample;
            break;
        }
    }
    if (from == nullptr || from == &end) {
        return {};
    }
    const float ms = std::chrono::duration<float, std::milli>(end.when - from->when).count();
    const float idle = std::chrono::duration<float, std::milli>(Clock::now() - end.when).count();
    if (ms < 4 || idle > 60) {
        return {};
    }
    return {(end.at.x - from->at.x) / ms * 1000.0f, (end.at.y - from->at.y) / ms * 1000.0f};
}

void tap(Application& app, Point at) {
    Gesture& g = gGesture;
    if (!alive(app, g.hit)) {
        return;
    }
    const std::vector<View*> chain = chainOf(g.hit, g.root);
    for (View* view : chain) {
        if (!alive(app, view)) {
            return;
        }
        if (view->onTap(at)) {
            return;
        }
        if (view->canFocus()) {
            flash(view);
            if (runBinding(view, Action::Confirm)) {
                return;
            }
        }
    }
}

void finish(Application& app, Point at) {
    Gesture& g = gGesture;
    g.active = false;
    if (g.longOwner != nullptr) {
        if (alive(app, g.longOwner)) {
            g.longOwner->onLongPressEnd();
        }
        return;
    }
    if (g.owner != nullptr) {
        if (alive(app, g.owner)) {
            g.owner->dragEnd(velocity());
        }
        return;
    }
    if (!g.dragging && !g.dead && !g.longFired) {
        tap(app, at);
    }
}

void longPress(Application& app) {
    Gesture& g = gGesture;
    g.longFired = true;
    if (!alive(app, g.hit)) {
        return;
    }
    for (View* view : chainOf(g.hit, g.root)) {
        if (view->onLongPress(g.start)) {
            g.longOwner = view;
            platform::haptic();
            return;
        }
        if (view->canFocus()) {
            bool bound = false;
            for (const ActionBinding& binding : view->bindings()) {
                bound = bound || binding.action == Action::Options;
            }
            if (bound) {
                platform::haptic();
                flash(view);
                runBinding(view, Action::Options);
                return;
            }
        }
    }
    g.longFired = false;
    g.heldMs = -1e9f;
}

}  // namespace

void cancelTouch() {
    const Gesture ended = gGesture;
    gGesture = Gesture{};
    const Application* app = Application::current();
    if (app == nullptr) {
        return;
    }
    if (alive(*app, ended.longOwner)) {
        ended.longOwner->onLongPressEnd();
    } else if (alive(*app, ended.owner)) {
        ended.owner->dragEnd({});
    }
}

void handlePointer(Application& app, const platform::Event& event) {
    Gesture& g = gGesture;
    const Point at{event.x, event.y};
    app.focus().setQuiet(true);
    switch (event.type) {
    case platform::Event::Type::PointerDown:
        begin(app, at);
        return;
    case platform::Event::Type::PointerMove:
        if (g.active) {
            g.samples.push_back({at, Clock::now()});
            if (g.samples.size() > 24) {
                g.samples.erase(g.samples.begin());
            }
            drag(app, at);
        }
        return;
    case platform::Event::Type::PointerUp:
        if (g.active) {
            finish(app, at);
        }
        return;
    case platform::Event::Type::PinchStart: {
        View* hit = g.hit;
        View* root = g.root;
        if (g.active && g.owner != nullptr && alive(app, g.owner)) {
            g.owner->dragEnd({});
        }
        if (g.longOwner != nullptr && alive(app, g.longOwner)) {
            g.longOwner->onLongPressEnd();
        }
        g = Gesture{};
        gPinched = nullptr;
        if (alive(app, hit)) {
            for (View* view : chainOf(hit, root)) {
                if (view->onPinch(View::PinchPhase::Start, 1)) {
                    gPinched = view;
                    break;
                }
            }
        }
        return;
    }
    case platform::Event::Type::PinchMove:
    case platform::Event::Type::PinchEnd:
        if (gPinched != nullptr && alive(app, gPinched)) {
            const bool end = event.type == platform::Event::Type::PinchEnd;
            gPinched->onPinch(end ? View::PinchPhase::End : View::PinchPhase::Move, event.ratio);
            if (end) {
                gPinched = nullptr;
            }
        }
        return;
    default:
        return;
    }
}

bool tickTouch(Application& app, float dtMs) {
    Gesture& g = gGesture;
    bool redraw = false;
    if (gFlash.leftMs > 0) {
        gFlash.leftMs -= dtMs;
        redraw = true;
    }
    if (g.active && !g.dragging && !g.longFired && !g.dead) {
        const float before = g.heldMs;
        g.heldMs += dtMs;
        redraw = redraw || (before < kShowPressMs && g.heldMs >= kShowPressMs);
        if (g.heldMs >= kLongPressMs) {
            longPress(app);
            redraw = true;
        }
    }
    return redraw;
}

void drawTouch(NVGcontext* vg, const Application& app) {
    const Gesture& g = gGesture;
    Rect rect;
    float radius = 0;
    float alpha = 0;
    if (g.active && !g.dragging && !g.dead && g.heldMs >= kShowPressMs && g.hit != nullptr && alive(app, g.hit) &&
        g.hit->canFocus() && !g.hit->quietPress) {
        rect = g.hit->absoluteFrame();
        radius = g.hit->cornerRadius;
        alpha = 26;
    } else if (gFlash.leftMs > 0) {
        rect = gFlash.rect;
        radius = gFlash.radius;
        alpha = 30 * gFlash.leftMs / kFlashMs;
    }
    if (alpha < 1) {
        return;
    }
    const Color ink = theme().text;
    nvgBeginPath(vg);
    if (radius > 0) {
        nvgRoundedRect(vg, rect.x, rect.y, rect.width, rect.height, radius);
    } else {
        nvgRect(vg, rect.x, rect.y, rect.width, rect.height);
    }
    nvgFillColor(vg, nvgRGBA(ink.r, ink.g, ink.b, static_cast<unsigned char>(alpha)));
    nvgFill(vg);
}

}  // namespace playtube::ui
