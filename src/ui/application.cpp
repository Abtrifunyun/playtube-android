#include "ui/bidi.hpp"
#include "ui/application.hpp"
#include "ui/text.hpp"

#include <nanovg.h>

#include <algorithm>
#include <cmath>

#include "core/utf.hpp"
#include "platform/platform.hpp"
#include "ui/context.hpp"
#include "ui/draw.hpp"
#include "ui/halo.hpp"
#include "ui/hints.hpp"
#include "ui/i18n.hpp"
#include "ui/label.hpp"
#include "ui/list.hpp"
#include "ui/touch.hpp"
#include "ui/kinetic.hpp"
#include "ui/viewport.hpp"

namespace playtube::ui {

namespace {

Application* gCurrent = nullptr;

void markAll(View& view) {
    view.markDirty();
    for (const auto& child : view.children()) {
        markAll(*child);
    }
}

}  // namespace

Screen::Screen() {
    width = SizeSpec::fill();
    height = SizeSpec::fill();
    rememberFocus = true;
}

Application::Application(Services services, Size screen) : services_(services), screen_(screen) {
    gCurrent = this;
    Context& ctx = context();
    ctx.animator = &animator_;
    ctx.focus = &focus_;
    ctx.images = services_.images;
    ctx.metrics = &services_.metrics;
    root_ = std::make_unique<Stack>();
    root_->background = Color{0, 0, 0, 0};  // the frame is cleared to the background colour (clearColor())
    auto layer = std::make_unique<Stack>();
    layer->width = SizeSpec::fill();
    layer->height = SizeSpec::fill();
    screenLayer_ = static_cast<Stack*>(root_->addChild(std::move(layer)));
}

Application::~Application() {
    root_.reset();
    Context& ctx = context();
    ctx.animator = nullptr;
    ctx.focus = nullptr;
    ctx.images = nullptr;
    ctx.metrics = nullptr;
    if (gCurrent == this) {
        gCurrent = nullptr;
    }
}

Application* Application::current() { return gCurrent; }

void Application::setVideoSource(VideoSource* source) {
    videoSource_ = source;
    if (root_) {  // null while the application is being destroyed (the player unregisters then)
        root_->background = Color{0, 0, 0, 0};  // the frame is cleared to the background (clearColor())
    }
    redraw_ = true;
}

void Application::setBackgroundImage(int imageId, int width, int height) {
    backgroundImage_ = imageId;
    backgroundWidth_ = width;
    backgroundHeight_ = height;
    root_->background = Color{0, 0, 0, 0};  // cleared to the background colour, not painted over it
    redraw_ = true;
}

Color Application::clearColor() const {
    if (videoSource_ != nullptr && videoSource_->underUi()) {
        return {0, 0, 0, 0};
    }
    return withAlpha(theme().background, 255);
}

bool Application::backgroundShown() const {
    if (backgroundImage_ <= 0 || videoSource_ != nullptr) {
        return false;
    }
    const Screen* screen = top();
    return screen == nullptr || screen->opacity < 1 || !screen->coversBackground();
}

Screen* Application::top() const { return screens_.empty() ? nullptr : screens_.back(); }

void Application::resize(Size size) {
    screen_ = size;
    cancelTouch();
    markAll(*root_);
    redraw_ = true;
}

void Application::setDock(std::unique_ptr<View> dock) {
    if (dock_ != nullptr) {
        root_->takeChild(dock_).reset();
        dock_ = nullptr;
    }
    if (dock) {
        dock_ = root_->addChild(std::move(dock));
    }
    redraw_ = true;
}

void Application::setDockShown(bool shown) {
    if (dock_ != nullptr && dock_->visible != shown) {
        dock_->visible = shown;
        root_->markDirty();
        redraw_ = true;
    }
}

void Application::setFloating(std::unique_ptr<Screen> screen) {
    if (floating_ != nullptr) {
        Screen* leaving = floating_;
        closeModalsOf(leaving);
        leaving->onHide();
        floating_ = nullptr;
        floatingFront_ = false;
        root_->takeChild(leaving).reset();
        coverScreens(false);
    }
    if (screen) {
        floating_ = static_cast<Screen*>(root_->addChild(std::move(screen)));
        floating_->onShow();
    }
    refocus();
}

void Application::setFloatingFront(bool front) {
    if (floating_ == nullptr || floatingFront_ == front) {
        return;
    }
    floatingFront_ = front;
    cancelTouch();
    refocus();
}

void Application::coverScreens(bool covered) {
    if (screenLayer_->opacity != (covered ? 0.0f : 1.0f)) {
        screenLayer_->opacity = covered ? 0.0f : 1.0f;
        redraw_ = true;
    }
}

std::vector<View*> Application::touchRoots() const {
    if (!modals_.empty()) {
        return {modals_.back().view};
    }
    std::vector<View*> roots;
    if (floating_ != nullptr) {
        roots.push_back(floating_);
        if (floatingFront_) {
            return roots;
        }
    }
    if (dock_ != nullptr && dock_->visible) {
        roots.push_back(dock_);
    }
    if (top() != nullptr) {
        roots.push_back(top());
    }
    return roots;
}

Screen* Application::push(std::unique_ptr<Screen> screen) {
    if (Screen* previous = top()) {
        previous->onHide();
        previous->visible = false;
    }
    Screen* raw = static_cast<Screen*>(screenLayer_->addChild(std::move(screen)));
    screens_.push_back(raw);
    enter(raw, theme().pushMs, raw->enterRise);
    raw->onShow();
    refocus();
    return raw;
}

void Application::enter(Screen* screen, float durationMs, float rise) {
    animator_.cancel(screen);
    if (!transitions_) {
        screen->opacity = 1;
        screen->shiftY = 0;
        return;
    }
    screen->opacity = 0;
    screen->shiftY = rise;
    animator_.animate(&screen->opacity, 1, durationMs, Easing::Smooth, screen);
    if (rise != 0) {
        animator_.animate(&screen->shiftY, 0, durationMs, Easing::Smooth, screen);
    }
}

void Application::pop() {
    if (screens_.size() <= 1) {
        return;
    }
    Screen* leaving = screens_.back();
    closeModalsOf(leaving);
    leaving->onHide();
    screens_.pop_back();
    screenLayer_->takeChild(leaving).reset();
    Screen* back = top();
    back->visible = true;
    back->markDirty();
    enter(back, theme().popMs, 0);
    back->onShow();
    refocus();
}

Screen* Application::replace(std::unique_ptr<Screen> screen) {
    closeScreens();
    Screen* raw = push(std::move(screen));
    enter(raw, theme().popMs, 0);
    return raw;
}

void Application::closeScreens() {
    if (!viewport().touch) {
        setFloating(nullptr);
    }
    while (!modals_.empty()) {
        closeModal();
    }
    if (Screen* leaving = top()) {
        leaving->onHide();
    }
    while (!screens_.empty()) {
        Screen* leaving = screens_.back();
        screens_.pop_back();
        screenLayer_->takeChild(leaving).reset();
    }
}

Screen* Application::replaceTop(std::unique_ptr<Screen> screen) {
    if (!screens_.empty()) {
        Screen* leaving = screens_.back();
        closeModalsOf(leaving);
        leaving->onHide();
        screens_.pop_back();
        screenLayer_->takeChild(leaving).reset();
    }
    Screen* raw = static_cast<Screen*>(screenLayer_->addChild(std::move(screen)));
    screens_.push_back(raw);
    enter(raw, theme().popMs, 0);
    raw->onShow();
    refocus();
    return raw;
}

void Application::showModal(std::unique_ptr<View> modal, View* returnFocus) {
    modal->width = SizeSpec::fill();
    modal->height = SizeSpec::fill();
    modals_.push_back({root_->addChild(std::move(modal)), front(), returnFocus});
    refocus();
}

void Application::closeModal() {
    if (modals_.empty()) {
        return;
    }
    View* modal = modals_.back().view;
    View* back = modals_.back().returnFocus;
    modals_.pop_back();
    if (modal == editor_) {
        editor_ = nullptr;
        editLabel_ = nullptr;
        if (!systemKeyboard_ && textDone_) {  // closed without finishEditing: the request ends, cancelled
            platform::setTextEvents(false);
            auto done = std::move(textDone_);
            textDone_ = nullptr;
            done(std::nullopt);
        }
    }
    root_->takeChild(modal).reset();
    refocus();
    // the view that opened it, if it is still in the scope (checked by address before it is touched)
    if (back != nullptr && focus_.scope() != nullptr && focus_.scope()->containsPointer(back) && back->canFocus()) {
        focus_.focus(back);
    }
}

void Application::closeModalsOf(const Screen* screen) {
    while (!modals_.empty() && modals_.back().owner == screen) {
        closeModal();
    }
}

void Application::refocus() {
    redraw_ = true;
    View* scope = !modals_.empty() ? modals_.back().view : static_cast<View*>(front());
    focus_.setScope(scope);
    if (scope != nullptr) {
        root_->place({0, 0, screen_.width, screen_.height}, services_.metrics);
        focus_.focus(scope);
    }
}

void Application::toast(std::string text, float durationMs) {
    toastText_ = std::move(text);
    toastLeftMs_ = durationMs;
    redraw_ = true;
}

void Application::requestText(const platform::TextInputRequest& request,
                              std::function<void(std::optional<std::string>)> done) {
    if (textDone_) {
        return;  // one editor at a time
    }
    textDone_ = std::move(done);
    if (platform::systemKeyboardAvailable() && platform::openSystemKeyboard(request)) {
        systemKeyboard_ = true;
        return;
    }
    systemKeyboard_ = false;
    editText_ = request.initial;
    auto overlay = std::make_unique<Stack>();
    overlay->background = theme().scrim;
    overlay->horizontal = CrossAlign::Center;
#ifdef __ANDROID__
    overlay->vertical = CrossAlign::Start;
#else
    overlay->vertical = CrossAlign::Center;
#endif
    overlay->name = "editor";
    auto* card = overlay->add<Box>(Axis::Column);
#ifdef __ANDROID__
    card->margin.top = 36;
#endif
    card->width = SizeSpec::fixed(900);
    card->padding = Insets::all(theme().spacingXl);
    card->gap = theme().spacingM;
    card->background = theme().surface;
    card->cornerRadius = theme().radius * 2;
    card->focusable = true;
    card->add<Label>(request.title, FontStyle{theme().fontTitle, FontWeight::SemiBold});
    editLabel_ = card->add<Label>(editText_ + "|", FontStyle{theme().fontHeading, FontWeight::Regular});
    editLabel_->width = SizeSpec::fill();
    card->bind(platform::Action::Confirm, tr("ui.done"), [this] {
        finishEditing(true);
        return true;
    });
    card->bind(platform::Action::Back, tr("ui.cancel"), [this] {
        finishEditing(false);
        return true;
    });
    editor_ = overlay.get();
    showModal(std::move(overlay));
    platform::setTextEvents(true);
}

void Application::finishEditing(bool accepted) {
    platform::setTextEvents(false);
    auto done = std::move(textDone_);
    textDone_ = nullptr;
    const std::string text = editText_;
    if (editor_ != nullptr) {
        while (!modals_.empty() && modals_.back().view != editor_) {
            closeModal();
        }
        closeModal();
    }
    if (done) {
        done(accepted ? std::optional<std::string>(text) : std::nullopt);
    }
}

void Application::handle(const platform::Event& event) {
    redraw_ = true;
    if (platform::isPointer(event.type) || platform::isPinch(event.type)) {
        platform::Event scaled = event;
        scaled.x /= viewport().scale;
        scaled.y /= viewport().scale;
        handlePointer(*this, scaled);
        return;
    }
    if (event.type == platform::Event::Type::Foreground) {
        return;
    }
    if (event.type == platform::Event::Type::Background) {
        if (videoSource_ != nullptr) {
            videoSource_->appSuspended();
        }
        return;
    }
    repeating_ = false;
    if (event.type == platform::Event::Type::ActionDown || event.type == platform::Event::Type::ActionUp) {
        bool& held = held_[static_cast<int>(event.action)];
        repeating_ = held && event.type == platform::Event::Type::ActionDown;
        held = event.type == platform::Event::Type::ActionDown;
    }
    if (editor_ != nullptr && event.type == platform::Event::Type::Text) {
        editText_ += event.text;
        editLabel_->setText(editText_ + "|");
        return;
    }
    if (editor_ != nullptr && event.type == platform::Event::Type::EditDelete) {
        editText_.resize(core::previousCodePointStart(editText_, editText_.size()));
        editLabel_->setText(editText_ + "|");
        return;
    }
    if (event.type != platform::Event::Type::ActionDown) {
        return;
    }
    if (viewport().touch && event.action != platform::Action::Back) {
        focus_.setQuiet(false);
    }
    if (focus_.dispatch(event.action)) {
        return;
    }
    if (event.action == platform::Action::Back) {
        if (!modals_.empty()) {
            closeModal();
#ifdef __ANDROID__
        } else if (screens_.size() <= 1) {
            platform::minimize();
#endif
        } else {
            pop();
        }
    }
}

void Application::backPressed() { handle(platform::actionEvent(platform::Event::Type::ActionDown, platform::Action::Back)); }

void Application::after(float delayMs, std::function<void()> action, const core::CancelToken& token) {
    timers_.push_back({delayMs, nullptr, std::move(action), token});
}

void Application::update(float dtMs) {
    Context& ctx = context();
    ctx.timeMs += dtMs;
    if (themeGeneration_ != themeGeneration()) {
        themeGeneration_ = themeGeneration();
        root_->onThemeChanged();
        redraw_ = true;
    }
    if (services_.mainQueue.drain() > 0) {
        redraw_ = true;
    }
    const bool wasAnimating = animator_.active();
    if (wasAnimating) {
        redraw_ = true;  // includes the tick that ends an animation
    }
    animator_.tick(dtMs);
    const bool scrolling = Kinetic::tickAll(dtMs) || ctx.redrawNextFrame;
    if (scrolling || tickTouch(*this, dtMs)) {
        redraw_ = true;
    }
    if (services_.images != nullptr && services_.images->uploadPending() > 0) {
        redraw_ = true;
    }
    if (!timers_.empty()) {
        for (Timer& timer : timers_) {
            timer.leftMs -= dtMs;
        }
        std::size_t most = timers_.size();
        while (most-- > 0) {
            auto due = timers_.end();
            for (auto it = timers_.begin(); it != timers_.end();) {
                if (it->token.cancelled()) {
                    it = timers_.erase(it);
                    due = timers_.end();
                    it = timers_.begin();
                    continue;
                }
                if (it->leftMs <= 0 && (due == timers_.end() || it->leftMs < due->leftMs)) {
                    due = it;
                }
                ++it;
            }
            if (due == timers_.end()) {
                break;
            }
            const std::function<void()> action = std::move(due->action);
            timers_.erase(due);
            action();
            redraw_ = true;
        }
    }
    if (toastLeftMs_ > 0) {
        toastLeftMs_ -= dtMs;
        redraw_ = true;  // includes the frame that removes it
    }
    if (textDone_ && systemKeyboard_) {
        std::string text;
        const platform::KeyboardStatus status = platform::pollSystemKeyboard(text);
        if (status == platform::KeyboardStatus::Done || status == platform::KeyboardStatus::Cancelled ||
            status == platform::KeyboardStatus::Failed) {
            auto done = std::move(textDone_);
            textDone_ = nullptr;
            systemKeyboard_ = false;
            done(status == platform::KeyboardStatus::Done ? std::optional<std::string>(text) : std::nullopt);
        }
    }
    if (root_->needsLayout()) {
        redraw_ = true;
        root_->place({0, 0, screen_.width, screen_.height}, services_.metrics);
    } else if (wasAnimating || scrolling) {
        VirtualList::syncAll(services_.metrics);
    }
    // focus ring: glides from the previous focus to the new one (from the new one itself after a screen that had the
    // focus: not from the screen's edges)
    View* focused = focus_.focused();
    if (focused != ringView_) {
        ringFrom_ = ringView_ != nullptr && !ringOnScreen_ ? ring_
                                                           : (focused != nullptr ? focused->absoluteFrame() : Rect{});
        ringView_ = focused;
        ringOnScreen_ = dynamic_cast<const Screen*>(focused) != nullptr;
        ringProgress_ = 0;
        redraw_ = true;
    }
    if (focused != nullptr) {
        if (ringProgress_ < 1.0f) {
            redraw_ = true;
        }
        ringProgress_ = std::min(1.0f, ringProgress_ + dtMs / theme().focusMs);
        ring_ = lerp(ringFrom_, focused->absoluteFrame(), ease(Easing::EaseOutCubic, ringProgress_));
    }
}

void Application::markDrawn() {
    Context& ctx = context();
    redraw_ = ctx.redrawNextFrame;
    ctx.redrawNextFrame = false;
}

// A screen that has the focus itself (the player: its picture, nothing in it focused) shows no frame: around the
// whole screen it would only be a frame flying to the screen's edges.
bool Application::focusRingShown() const {
    return !focus_.quiet() && ringView_ != nullptr && !ringOnScreen_ && !ringView_->drawsOwnFocus && ringView_ != editor_ &&
           !(editor_ != nullptr && editor_->isAncestorOf(ringView_));
}

void Application::draw(NVGcontext* vg) const {
    if (backgroundShown()) {
        // only the lit rows: the frame is cleared to the background colour (clearColor()) below them
        const NVGpaint paint = nvgImagePattern(vg, 0, 0, static_cast<float>(backgroundWidth_),
                                               static_cast<float>(backgroundHeight_), 0, backgroundImage_, 1);
        nvgBeginPath(vg);
        nvgRect(vg, 0, 0, static_cast<float>(backgroundWidth_),
                static_cast<float>(backgroundLitRows(backgroundHeight_, theme())));
        nvgFillPaint(vg, paint);
        nvgFill(vg);
    }
    root_->draw(vg);
    if (focusRingShown()) {
        const float grow = theme().focusRingWidth / 2 + 2;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, ring_.x - grow, ring_.y - grow, ring_.width + 2 * grow, ring_.height + 2 * grow,
                       ringView_->cornerRadius + grow);
        nvgStrokeColor(vg, nvgColor(theme().focusRing));
        nvgStrokeWidth(vg, theme().focusRingWidth);
        nvgStroke(vg);
    }
    if (viewport().touch) {
        drawTouch(vg, *this);
        drawToast(vg);
        return;
    }
    if (toastLeftMs_ > 0 && !toastText_.empty()) {
        nvgFontFace(vg, fontFace(FontWeight::Regular));
        nvgFontSize(vg, theme().fontBody);
        float bounds[4];
        const std::string shown = visualOrder(toastText_);  // a title in it may read right to left
        const float textWidth = nvgTextBounds(vg, 0, 0, shown.c_str(), nullptr, bounds);
        const float w = textWidth + 2 * theme().spacingL;
        const float h = theme().fontBody + 2 * theme().spacingM;
        const float x = (screen_.width - w) / 2;
        const float y = screen_.height - 160;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, w, h, h / 2);
        nvgFillColor(vg, nvgColor(theme().surfaceFocused));
        nvgFill(vg);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, nvgColor(theme().text));
        nvgText(vg, screen_.width / 2, y + h / 2 + middleAlignedShift(theme().fontBody), shown.c_str(), nullptr);
    }
    const View* scope = focus_.scope();
    if (scope != nullptr && !scope->hidesHints) {
        drawHints(vg, hintItems(focus_.actionChain(), navigable(scope), !modals_.empty() || screens_.size() > 1),
                  screen_.width, screen_.height);
    }
}

void Application::drawToast(NVGcontext* vg) const {
    if (toastLeftMs_ <= 0 || toastText_.empty()) {
        return;
    }
    const FontStyle style{theme().fontBody, FontWeight::Regular};
    const float margin = theme().spacingL;
    const float inner = std::min(screen_.width - 2 * margin, 900.0f) - 2 * theme().spacingL;
    const std::vector<std::string> lines = services_.metrics.breakLines(toastText_, style, inner, 3);
    const float lineHeight = services_.metrics.lineHeight(style);
    float widest = 0;
    for (const std::string& line : lines) {
        widest = std::max(widest, services_.metrics.measure(line, style));
    }
    const float w = widest + 2 * theme().spacingL;
    const float h = lineHeight * static_cast<float>(lines.size()) + 2 * theme().spacingM;
    float bottom = viewport().safe.bottom + theme().spacingL;
    if (dock_ != nullptr && dock_->visible && !floatingFront()) {
        bottom += dock_->frame.height + 110;
    }
    const float x = (screen_.width - w) / 2;
    const float y = screen_.height - bottom - h;
    nvgBeginPath(vg);
    nvgRoundedRect(vg, x, y, w, h, 14);
    nvgFillColor(vg, nvgColor(theme().text));
    nvgFill(vg);
    nvgFontFace(vg, fontFace(FontWeight::Regular));
    nvgFontSize(vg, theme().fontBody);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_TOP);
    nvgFillColor(vg, nvgColor(theme().background));
    float lineY = y + theme().spacingM + topAlignedShift(style.size, lineHeight);
    for (const std::string& line : lines) {
        const std::string shown = visualOrder(line);
        nvgText(vg, screen_.width / 2, lineY, shown.c_str(), nullptr);
        lineY += lineHeight;
    }
}

void Application::after(float delayMs, const void* owner, std::function<void()> action) {
    timers_.push_back({delayMs, owner, std::move(action), {}});
}

void Application::cancelTimers(const void* owner) {
    timers_.erase(std::remove_if(timers_.begin(), timers_.end(), [owner](const Timer& t) { return t.owner == owner; }),
                  timers_.end());
}

}  // namespace playtube::ui
