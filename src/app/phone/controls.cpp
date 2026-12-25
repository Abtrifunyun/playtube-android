#include "app/phone/controls.hpp"

#include <nanovg.h>

#include <algorithm>
#include <cmath>
#include <sstream>

#include "app/phone/phone.hpp"
#include "app/shell/chrome.hpp"
#include "core/utf.hpp"
#include "platform/platform.hpp"
#include "ui/draw.hpp"
#include "youtube/storyboard.hpp"

namespace playtube::app::phone {

namespace {

constexpr float kHideMs = 3200;
constexpr float kDoubleTapMs = 280;
constexpr float kJumpMs = 700;
const ui::Color kWhite{255, 255, 255, 255};
const ui::Color kRed{0xFF, 0x00, 0x33, 0xFF};

ui::Color white(int alpha) { return {255, 255, 255, static_cast<std::uint8_t>(alpha)}; }

Chip* overlayChip(ui::Box* row, const std::string& label, const std::string& icon, std::function<void()> press) {
    auto* chip = row->add<Chip>(label, std::move(press), icon);
    chip->background = ui::Color{0, 0, 0, 0x70};
    return chip;
}

void paintChip(Chip* chip) { chip->paint({0, 0, 0, 0x78}, kWhite); }

}  // namespace

SeekBar::SeekBar() {
    name = "seek bar";
    touchable = true;
    height = ui::SizeSpec::fixed(kHeight);
}

void SeekBar::set(double position, double duration, double loaded) {
    position_ = position;
    loaded_ = loaded;
    if (duration != duration_) {
        duration_ = duration;
        drawnAt_ = -1;
    }
    const float k = duration_ > 0 ? frame.width * ui::viewport().scale / static_cast<float>(duration_) : 0;
    const int at = static_cast<int>(static_cast<float>(position_) * k);
    const int until = static_cast<int>(static_cast<float>(loaded_) * k) / 12;
    if (at != drawnAt_ || until != drawnLoaded_) {
        drawnAt_ = at;
        drawnLoaded_ = until;
        ui::context().redrawNextFrame = true;
    }
}

void SeekBar::setMarks(const std::vector<youtube::Segment>& segments, std::vector<double> chapters) {
    segments_ = segments;
    chapters_ = std::move(chapters);
    markDirty();
}

void SeekBar::setHeat(std::vector<float> heat) {
    heat_ = std::move(heat);
    markDirty();
}

void SeekBar::setActive(bool active) {
    if (active_ != active) {
        active_ = active;
        markDirty();
    }
}

double SeekBar::secondsAt(float x) const {
    const float part = std::clamp((x - absoluteFrame().x) / std::max(1.0f, frame.width), 0.0f, 1.0f);
    return static_cast<double>(part) * duration_;
}

bool SeekBar::onTap(ui::Point at) {
    if (duration_ <= 0 || !onSeek) {
        return false;
    }
    onSeek(secondsAt(at.x));
    return true;
}

bool SeekBar::acceptsDrag(bool horizontal, ui::Point at, float delta) {
    (void)at;
    (void)delta;
    return horizontal && duration_ > 0;
}

void SeekBar::scrubStart() {
    scrubbing_ = true;
    target_ = position_;
    platform::haptic();
    markDirty();
}

void SeekBar::scrubBy(double seconds) {
    const int before = chapters_.empty() ? 0 : static_cast<int>(std::upper_bound(chapters_.begin(), chapters_.end(), target_) - chapters_.begin());
    target_ = std::clamp(target_ + seconds, 0.0, duration_);
    const int after = chapters_.empty() ? 0 : static_cast<int>(std::upper_bound(chapters_.begin(), chapters_.end(), target_) - chapters_.begin());
    if (before != after) {
        platform::haptic();
    }
    ui::context().redrawNextFrame = true;
    if (onScrub) {
        const auto run = onScrub;
        run();
    }
}

void SeekBar::scrubEnd(bool apply) {
    scrubbing_ = false;
    if (apply && onSeek) {
        onSeek(target_);
    }
    markDirty();
    if (onScrub) {
        const auto run = onScrub;
        run();
    }
}

void SeekBar::dragStart(ui::Point at) {
    scrubStart();
    target_ = secondsAt(at.x);
}

void SeekBar::dragMove(ui::Point at, ui::Point delta) {
    (void)delta;
    scrubBy(secondsAt(at.x) - target_);
}

void SeekBar::dragEnd(ui::Point velocity) {
    (void)velocity;
    scrubEnd(true);
}

void SeekBar::draw(NVGcontext* vg) const {
    if (duration_ <= 0) {
        return;
    }
    const float thick = scrubbing_ ? 9 : active_ ? 6 : 4;
    const float y = kTrackAt - thick / 2;
    const double shownAt = scrubbing_ ? target_ : position_;
    const auto at = [this](double seconds) {
        return static_cast<float>(std::clamp(seconds / duration_, 0.0, 1.0)) * frame.width;
    };
    if (scrubbing_ && heat_.size() > 2) {
        const float tall = 50;
        const float base = y - 2;
        nvgBeginPath(vg);
        nvgMoveTo(vg, 0, base);
        const float step = frame.width / static_cast<float>(heat_.size() - 1);
        float lastX = 0;
        float lastY = base - heat_[0] * tall;
        nvgLineTo(vg, 0, lastY);
        for (std::size_t i = 1; i < heat_.size(); ++i) {
            const float x = step * static_cast<float>(i);
            const float hy = base - heat_[i] * tall;
            nvgBezierTo(vg, (lastX + x) / 2, lastY, (lastX + x) / 2, hy, x, hy);
            lastX = x;
            lastY = hy;
        }
        nvgLineTo(vg, frame.width, base);
        nvgClosePath(vg);
        nvgFillColor(vg, ui::nvgColor(white(0x70)));
        nvgFill(vg);
    }
    const auto strip = [&](float from, float to, ui::Color color) {
        if (to <= from) {
            return;
        }
        nvgBeginPath(vg);
        nvgRect(vg, from, y, to - from, thick);
        nvgFillColor(vg, ui::nvgColor(color));
        nvgFill(vg);
    };
    strip(0, frame.width, white(0x50));
    strip(at(shownAt), at(loaded_), white(0x60));
    for (const youtube::Segment& segment : segments_) {
        strip(at(segment.start), std::max(at(segment.start) + 3, at(segment.end)), {0xF5, 0xC5, 0x18, 0xFF});
    }
    strip(0, at(shownAt), kRed);
    for (const double start : chapters_) {
        if (start > 0 && start < duration_) {
            strip(at(start) - 1.5f, at(start) + 1.5f, {0, 0, 0, 0xFF});
        }
    }
    if (active_ || scrubbing_) {
        nvgBeginPath(vg);
        nvgCircle(vg, std::clamp(at(shownAt), 10.0f, frame.width - 10), kTrackAt, scrubbing_ ? 17 : 11);
        nvgFillColor(vg, ui::nvgColor(kRed));
        nvgFill(vg);
    }
}

Controls::Controls(ControlsHost& host) : host_(host) {
    name = "controls";
    touchable = true;
    clip = false;
    notice_ = add<ui::Box>(ui::Axis::Column);
    notice_->crossAlign = ui::CrossAlign::Center;
    notice_->align = ui::Align::Center;
    notice_->gap = 22;
    notice_->background = ui::Color{0, 0, 0, 0xB8};
    notice_->visible = false;
    noticeText_ = notice_->add<ui::Label>("", text(25));
    noticeText_->maxLines = 4;
    noticeText_->align = ui::TextAlign::Center;
    noticeText_->width = ui::SizeSpec::fill();
    noticeText_->color = kWhite;
    auto* buttons = notice_->add<ui::Box>(ui::Axis::Row);
    buttons->gap = 18;
    noticeCancel_ = buttons->add<Chip>("Cancel", [this] {
        if (upNext_) {
            setUpNext(-1);
        }
    });
    paintChip(noticeCancel_);
    noticeButton_ = buttons->add<Chip>("Try again", [this] {
        if (noticePress_) {
            const auto run = noticePress_;
            run();
        }
    });
    noticeButton_->paint(kWhite, {0x0F, 0x0F, 0x0F, 0xFF});

    top_ = add<ui::Box>(ui::Axis::Row);
    top_->crossAlign = ui::CrossAlign::Center;
    down_ = top_->add<IconTap>("expand_more", [this] { host_.fullscreen() ? host_.toggleFullscreen() : host_.minimise(); },
                               52.0f, 84.0f);
    auto* texts = top_->add<ui::Box>(ui::Axis::Column);
    texts->width = ui::SizeSpec::fill();
    title_ = texts->add<ui::Label>("", text(26, ui::FontWeight::SemiBold));
    title_->width = ui::SizeSpec::fill();
    title_->color = kWhite;
    lock_ = top_->add<IconTap>("lock_open", [this] { setLocked(true); }, 38.0f, 76.0f);
    autoplay_ = top_->add<IconTap>("autorenew", [this] {
        Settings& settings = host_.hostSession().settings();
        settings.autoplay = !settings.autoplay;
        host_.hostSession().saveSettings();
        toast(settings.autoplay ? "Autoplay on" : "Autoplay off");
        refresh();
    }, 38.0f, 76.0f);
    top_->add<IconTap>("cast", [] {
        platform::haptic();
        openInBrowser("cast:");
    }, 38.0f, 76.0f);
    captions_ = top_->add<IconTap>("closed_caption_off", [this] { host_.openCaptions(); }, 40.0f, 76.0f);
    settings_ = top_->add<IconTap>("settings", [this] { host_.openSettings(); }, 40.0f, 76.0f);

    centre_ = add<ui::Box>(ui::Axis::Row);
    centre_->crossAlign = ui::CrossAlign::Center;
    centre_->align = ui::Align::Center;
    centre_->gap = 70;
    previous_ = centre_->add<IconTap>("skip_previous", [this] { host_.playPrevious(); }, 58.0f, 96.0f);
    play_ = centre_->add<IconTap>("pause", [this] {
        if (Playback* playback = host_.playback()) {
            playback->setPaused(playback->playing());
            keep();
        }
    }, 76.0f, 124.0f);
    next_ = centre_->add<IconTap>("skip_next", [this] { host_.playNext(); }, 58.0f, 96.0f);
    for (IconTap* icon : {previous_, play_, next_}) {
        icon->plate = ui::Color{0, 0, 0, 0x58};
    }

    bottom_ = add<ui::Box>(ui::Axis::Row);
    bottom_->crossAlign = ui::CrossAlign::Center;
    bottom_->gap = 12;
    time_ = overlayChip(bottom_, "0:00", "", [this] { host_.openChapters(); });
    gap_ = bottom_->add<ui::View>();
    gap_->width = ui::SizeSpec::fill();
    actions_ = bottom_->add<ui::Box>(ui::Axis::Row);
    actions_->gap = 12;
    like_ = overlayChip(actions_, "", "thumb_up_off_alt", [this] {
        if (Playback* playback = host_.playback()) {
            playback->rate(true);
        }
    });
    dislike_ = overlayChip(actions_, "", "thumb_down_off_alt", [this] {
        if (Playback* playback = host_.playback()) {
            playback->rate(false);
        }
    });
    overlayChip(actions_, "", "chat_bubble_outline", [this] { host_.openComments(); });
    overlayChip(actions_, "", "playlist_add", [this] {
        if (Playback* playback = host_.playback()) {
            saveToPlaylist(host_.hostSession(), playback->id());
        }
    });
    overlayChip(actions_, "", "share", [this] {
        if (Playback* playback = host_.playback()) {
            shareVideo(playback->request().video);
        }
    });
    overlayChip(actions_, "", "more_horiz", [this] { host_.openMore(); });
    for (const auto& child : actions_->children()) {
        paintChip(static_cast<Chip*>(child.get()));
    }
    paintChip(time_);
    full_ = bottom_->add<IconTap>("fullscreen", [this] { host_.toggleFullscreen(); }, 46.0f, 76.0f);

    bar_ = add<SeekBar>();
    bar_->onSeek = [this](double seconds) {
        if (Playback* playback = host_.playback()) {
            playback->seek(seconds);
        }
        keep();
    };
    bar_->onScrub = [this] { shownSecond_ = -1; };
    preview_ = add<TrickplayPreview>();
    preview_->setAnchor(bar_, bar_);

    unlock_ = add<IconTap>("lock", [this] { setLocked(false); }, 48.0f, 100.0f);
    unlock_->plate = ui::Color{0, 0, 0, 0x90};
    for (IconTap* icon : {down_, autoplay_, captions_, settings_, previous_, play_, next_, full_, unlock_, lock_}) {
        icon->color = kWhite;
        icon->quietPress = true;
    }
    for (const auto& child : top_->children()) {
        if (auto* icon = dynamic_cast<IconTap*>(child.get())) {
            icon->color = kWhite;
            icon->quietPress = true;
        }
    }
    applyShown();
}

void Controls::layout(ui::TextMetrics& metrics) {
    const bool full = host_.fullscreen();
    const ui::Insets safe = full ? ui::viewport().safe : ui::Insets{};
    const float side = full ? std::max({safe.left, safe.right, 24.0f}) : 0;
    const float w = frame.width;
    const float h = frame.height;
    down_->setIcon(full && ui::viewport().portrait() ? "close_fullscreen" : "expand_more");
    top_->place({side, safe.top + (full ? 8.0f : 0.0f), w - 2 * side, 84}, metrics);
    centre_->gap = full ? 110 : 60;
    centre_->place({0, h / 2 - 64, w, 128}, metrics);
    const float barBottom = full ? h - std::max(safe.bottom, 20.0f) : h + SeekBar::kHeight - SeekBar::kTrackAt - 2;
    bar_->place({full ? side + 14 : 0, barBottom - SeekBar::kHeight, full ? w - 2 * side - 28 : w, SeekBar::kHeight}, metrics);
    const float rowBottom = full ? barBottom - SeekBar::kHeight + 14 : h - 10;
    actions_->visible = full;
    bottom_->place({side + 12, rowBottom - 76, w - 2 * side - 24, 76}, metrics);
    preview_->place({0, 0, w, h}, metrics);
    notice_->padding = {20, 40, 20, 40};
    notice_->place({0, 0, w, h}, metrics);
    unlock_->place({w / 2 - 50, h - 160 - safe.bottom, 100, 100}, metrics);
}

void Controls::applyShown() {
    const bool open = shown_ && !locked_ && !pip_;
    const bool noticed = notice_->visible;
    top_->visible = open || (noticed && !pip_ && !locked_);
    centre_->visible = open && !noticed;
    bottom_->visible = open && !noticed;
    unlock_->visible = locked_ && shown_ && !pip_;
    const Playback* playback = host_.playback();
    const bool full = host_.fullscreen();
    bar_->visible = !pip_ && !locked_ && !noticed && (open || !full || bar_->scrubbing()) && playback != nullptr && !playback->live();
    bar_->setActive(open);
    markDirty();
}

void Controls::keep() {
    hideAt_ = ui::context().timeMs + kHideMs;
}

void Controls::show(bool shown) {
    shown_ = shown;
    if (shown) {
        keep();
        refresh();
    }
    applyShown();
}

void Controls::setLocked(bool locked) {
    locked_ = locked;
    shown_ = true;
    keep();
    applyShown();
    if (locked) {
        toast("Screen locked");
    }
}

void Controls::setPictureInPicture(bool on) {
    pip_ = on;
    shown_ = false;
    applyShown();
}

void Controls::setMessage(const std::string& text, const std::string& button, std::function<void()> press) {
    upNext_ = false;
    notice_->visible = !text.empty();
    noticeText_->setText(text);
    noticeCancel_->visible = false;
    noticeButton_->visible = !button.empty();
    noticeButton_->setLabel(button);
    noticeButton_->paint(kWhite, {0x0F, 0x0F, 0x0F, 0xFF});
    noticePress_ = std::move(press);
    applyShown();
}

void Controls::setUpNext(int seconds) {
    if (seconds < 0) {
        upNext_ = false;
        setMessage("Finished", "Replay", [this] {
            if (Playback* playback = host_.playback()) {
                setMessage({}, {}, {});
                playback->replay();
            }
        });
        return;
    }
    const std::string line = "Up next in " + std::to_string(seconds) + "\n" + host_.nextTitle();
    if (!upNext_) {
        setMessage(line, "Play now", [this] { host_.playNext(); });
        upNext_ = true;
        noticeCancel_->visible = true;
        noticeText_->maxLines = 4;
        applyShown();
    } else if (noticeText_->text() != line) {
        noticeText_->setText(line);
    }
}

std::string Controls::timeText() const {
    Playback* playback = host_.playback();
    if (playback == nullptr) {
        return {};
    }
    if (playback->live()) {
        return "LIVE";
    }
    const double at = bar_->scrubbing() ? bar_->target() : playback->position();
    std::string line = clockText(at) + " / " + clockText(playback->duration());
    if (bar_->scrubbing() && playback->page() && playback->page()->mostReplayedAt >= 0 &&
        std::fabs(playback->page()->mostReplayedAt - at) < playback->duration() / 60) {
        return line + " \xC2\xB7 Most replayed";
    }
    const int chapter = playback->chapterAt(at);
    if (chapter >= 0 && playback->page()) {
        std::string name = core::withoutEmoji(playback->page()->chapters[static_cast<std::size_t>(chapter)].title);
        const std::size_t limit = host_.fullscreen() ? 60 : 26;
        if (name.size() > limit) {
            std::size_t cut = limit;
            while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xC0) == 0x80) {
                --cut;
            }
            name = name.substr(0, cut) + "\xE2\x80\xA6";
        }
        line += " \xC2\xB7 " + name;
    }
    return line;
}

void Controls::refresh() {
    Playback* playback = host_.playback();
    if (playback == nullptr) {
        return;
    }
    const bool full = host_.fullscreen();
    title_->setText(full ? playback->title() : std::string());
    lock_->visible = full;
    play_->setIcon(playback->ended() ? "replay" : playback->paused() ? "play_arrow" : "pause");
    previous_->color = host_.hasPrevious() ? kWhite : white(0x48);
    next_->color = host_.hasNext() ? kWhite : white(0x48);
    autoplay_->color = host_.hostSession().settings().autoplay ? kWhite : white(0x70);
    captions_->visible = !playback->streams().captions.empty();
    captions_->setIcon(playback->captionIndex() >= 0 ? "closed_caption" : "closed_caption_off");
    full_->setIcon(full ? "fullscreen_exit" : "fullscreen");
    like_->setIcon(playback->rating() == youtube::Rating::Like ? "thumb_up" : "thumb_up_off_alt");
    dislike_->setIcon(playback->rating() == youtube::Rating::Dislike ? "thumb_down" : "thumb_down_off_alt");
    std::vector<double> starts;
    if (playback->page()) {
        for (const youtube::Chapter& chapter : playback->page()->chapters) {
            starts.push_back(chapter.start);
        }
    }
    bar_->setMarks(playback->segments(), std::move(starts));
    std::vector<float> heat;
    if (playback->page()) {
        for (const youtube::HeatPoint& point : playback->page()->heatmap) {
            heat.push_back(static_cast<float>(std::clamp(point.intensity, 0.0, 1.0)));
        }
    }
    bar_->setHeat(std::move(heat));
    const std::string& spec = playback->streams().storyboardSpec;
    if (spec != storyboard_) {
        storyboard_ = spec;
        if (const auto board = youtube::parseStoryboard(spec, playback->streams().durationSeconds)) {
            player::TrickplayInfo info;
            info.width = board->width;
            info.height = board->height;
            info.tileWidth = board->columns;
            info.tileHeight = board->rows;
            info.thumbnailCount = board->count;
            info.intervalMs = board->intervalMs;
            preview_->setPictures(info, [sheets = *board](int sheet) { return sheets.sheetUrl(sheet); });
        }
    }
    shownSecond_ = -1;
    applyShown();
}

void Controls::tick() {
    Playback* playback = host_.playback();
    if (playback == nullptr) {
        return;
    }
    const double t = ui::context().timeMs;
    if (shown_ && !bar_->scrubbing() && t > hideAt_ && (locked_ || (playback->playing() && !playback->buffering()))) {
        ui::Application* app = ui::Application::current();
        if (app == nullptr || !app->hasModal()) {
            show(false);
        }
    }
    if (bar_->visible) {
        bar_->set(playback->position(), playback->duration(),
                  playback->state().loadedToEnd ? playback->duration() : playback->state().loadedUntil);
    }
    const double at = bar_->scrubbing() ? bar_->target() : playback->position();
    if (bottom_->visible) {
        const int second = static_cast<int>(at);
        if (second != shownSecond_) {
            shownSecond_ = second;
            time_->setLabel(timeText());
            paintChip(time_);
        }
    }
    preview_->update(bar_->scrubbing(), at, playback->duration(), 1, clockText(at));
    if (!bar_->scrubbing() && shown_ && playback->started()) {
        preview_->follow(at);
    }
    if (jumpSide_ != 0 && t > jumpUntil_) {
        jumpSide_ = 0;
        jumpTotal_ = 0;
        markDirty();
    }
    if (playback->buffering() && !notice_->visible && t - lastSpin_ > 15) {
        lastSpin_ = t;
        ui::context().redrawNextFrame = true;
    }
}

void Controls::jump(int direction) {
    Playback* playback = host_.playback();
    if (playback == nullptr || playback->live()) {
        return;
    }
    if (jumpSide_ != direction) {
        jumpTotal_ = 0;
    }
    jumpSide_ = direction;
    jumpTotal_ += 10;
    jumpUntil_ = ui::context().timeMs + kJumpMs;
    playback->seek(playback->position() + direction * 10);
    markDirty();
}

bool Controls::onTap(ui::Point at) {
    if (pip_) {
        return true;
    }
    const double t = ui::context().timeMs;
    const ui::Rect box = absoluteFrame();
    const float part = (at.x - box.x) / std::max(1.0f, box.width);
    const int side = part < 0.36f ? -1 : part > 0.64f ? 1 : 0;
    const bool twice = t - lastTapAt_ < kDoubleTapMs && std::fabs(static_cast<double>(at.x - lastTapX_)) < 160;
    lastTapAt_ = t;
    lastTapX_ = at.x;
    if (!locked_ && !notice_->visible && side != 0 && (twice || (jumpSide_ == side && t < jumpUntil_))) {
        if (shown_) {
            show(false);
        }
        jump(side);
        return true;
    }
    if (notice_->visible) {
        return true;
    }
    show(!shown_);
    return true;
}

bool Controls::onLongPress(ui::Point at) {
    (void)at;
    Playback* playback = host_.playback();
    if (locked_ || pip_ || playback == nullptr || !playback->playing() || playback->live()) {
        return false;
    }
    fast_ = true;
    playback->setSpeed(2.0, false);
    show(false);
    return true;
}

void Controls::onLongPressEnd() {
    fast_ = false;
    if (Playback* playback = host_.playback()) {
        playback->setSpeed(playback->speed(), false);
    }
    markDirty();
}

bool Controls::onPinch(PinchPhase phase, float ratio) {
    if (locked_ || !host_.fullscreen()) {
        return phase == PinchPhase::Start && !locked_;
    }
    pinch_ = ratio;
    if (phase == PinchPhase::End) {
        if (ratio > 1.12f) {
            host_.setFill(true);
            toast("Zoomed to fill");
        } else if (ratio < 0.9f) {
            host_.setFill(false);
            toast("Original");
        }
    }
    return true;
}

bool Controls::acceptsDrag(bool horizontal, ui::Point at, float delta) {
    (void)at;
    if (locked_ || pip_) {
        return false;
    }
    const Playback* playback = host_.playback();
    if (horizontal) {
        slide_ = playback != nullptr && !playback->live() && playback->duration() > 0 && !notice_->visible;
        dropping_ = false;
        return slide_;
    }
    slide_ = false;
    dropping_ = true;
    (void)delta;
    return true;
}

void Controls::dragStart(ui::Point at) {
    (void)at;
    if (slide_) {
        bar_->scrubStart();
        applyShown();
    }
}

void Controls::dragMove(ui::Point at, ui::Point delta) {
    (void)at;
    if (slide_) {
        const Playback* playback = host_.playback();
        const double whole = playback != nullptr ? playback->duration() : 0;
        const double across = std::min(whole, std::max(90.0, whole * 0.35));
        bar_->scrubBy(static_cast<double>(delta.x / std::max(1.0f, frame.width)) * across);
        return;
    }
    if (dropping_) {
        host_.dropBy(delta.y);
    }
}

void Controls::dragEnd(ui::Point velocity) {
    if (slide_) {
        slide_ = false;
        bar_->scrubEnd(true);
        applyShown();
        return;
    }
    if (dropping_) {
        dropping_ = false;
        host_.dropEnd(velocity.y);
    }
}

void Controls::draw(NVGcontext* vg) const {
    const bool open = shown_ && !locked_ && !pip_ && !notice_->visible;
    if (open) {
        nvgBeginPath(vg);
        nvgRect(vg, 0, 0, frame.width, frame.height);
        nvgFillColor(vg, nvgRGBA(0, 0, 0, 0x66));
        nvgFill(vg);
    }
    if (jumpSide_ != 0) {
        const float w = frame.width * 0.4f;
        const float x = jumpSide_ < 0 ? 0 : frame.width - w;
        nvgSave(vg);
        nvgIntersectScissor(vg, 0, 0, frame.width, frame.height);
        nvgBeginPath(vg);
        nvgEllipse(vg, jumpSide_ < 0 ? -w * 0.2f : frame.width + w * 0.2f, frame.height / 2, w * 1.1f, frame.height * 0.75f);
        nvgFillColor(vg, nvgRGBA(255, 255, 255, 0x30));
        nvgFill(vg);
        nvgRestore(vg);
        const float cx = x + w / 2;
        drawIcon(vg, jumpSide_ < 0 ? "fast_rewind" : "fast_forward", cx - 26, frame.height / 2 - 46, 52, kWhite);
        nvgFontFace(vg, ui::fontFace(ui::FontWeight::SemiBold));
        nvgFontSize(vg, 24);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        const std::string line = std::to_string(jumpTotal_) + " seconds";
        nvgText(vg, cx, frame.height / 2 + 28, line.c_str(), nullptr);
    }
    const auto pill = [&](const std::string& line, float y) {
        nvgFontFace(vg, ui::fontFace(ui::FontWeight::SemiBold));
        nvgFontSize(vg, 25);
        float bounds[4];
        const float wide = nvgTextBounds(vg, 0, 0, line.c_str(), nullptr, bounds) + 48;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, (frame.width - wide) / 2, y, wide, 52, 26);
        nvgFillColor(vg, nvgRGBA(0, 0, 0, 0xA8));
        nvgFill(vg);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgText(vg, frame.width / 2, y + 26 + ui::middleAlignedShift(25), line.c_str(), nullptr);
    };
    const float topRoom = (host_.fullscreen() ? ui::viewport().safe.top : 0) + 14;
    if (fast_) {
        pill("2x", topRoom);
    }
    Playback* playback = host_.playback();
    if (bar_->scrubbing() && !open) {
        pill(timeText(), frame.height - 120);
    }
    if (playback != nullptr && playback->buffering() && !notice_->visible) {
        const float turn = static_cast<float>(std::fmod(ui::context().timeMs / 170.0, 6.2831853));
        nvgBeginPath(vg);
        nvgArc(vg, frame.width / 2, frame.height / 2, open ? 72 : 34, turn, turn + 4.4f, NVG_CW);
        nvgStrokeColor(vg, nvgRGBA(255, 255, 255, 0xE0));
        nvgStrokeWidth(vg, 6);
        nvgStroke(vg);
    }
    drawChildren(vg);
    if (stats_ && playback != nullptr && !pip_) {
        std::istringstream lines(playback->stats());
        std::string line;
        nvgBeginPath(vg);
        nvgRect(vg, 12, topRoom + 70, std::min(frame.width - 24, 660.0f), 240);
        nvgFillColor(vg, nvgRGBA(0, 0, 0, 0xB0));
        nvgFill(vg);
        nvgFontFace(vg, ui::fontFace(ui::FontWeight::Regular));
        nvgFontSize(vg, 20);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        float y = topRoom + 82;
        while (std::getline(lines, line)) {
            nvgText(vg, 26, y, line.c_str(), nullptr);
            y += 31;
        }
    }
}

}  // namespace playtube::app::phone
