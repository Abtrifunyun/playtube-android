#include "app/phone/shorts.hpp"

#include <nanovg.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <set>
#include <utility>

#include "app/phone/panels.hpp"
#include "app/shell/chrome.hpp"
#include "core/log.hpp"
#include "core/utf.hpp"
#include "platform/android/bridge.hpp"
#include "platform/platform.hpp"
#include "ui/draw.hpp"
#include "ui/sprites.hpp"
#include "youtube/search_filters.hpp"

namespace playtube::app::phone {

namespace {

ShortsPage* gActive = nullptr;
const ui::Color kWhite{255, 255, 255, 255};

std::string upright(const youtube::Video& video) { return "https://i.ytimg.com/vi/" + video.id + "/oardefault.jpg"; }

core::Result<youtube::VideoPage> shortsFor(AppSession& session, int round, std::vector<std::string> topics,
                                           const core::CancelToken& cancel) {
    youtube::VideoPage out;
    if (round == 0 && session.account().signedIn()) {
        auto home = session.signedIn<youtube::VideoPage>(
            [&](const std::string& token) { return session.youtube().feed("FEwhat_to_watch", token, cancel); }, cancel);
        if (home.ok()) {
            for (youtube::Video& video : home.value().items) {
                if (video.isShort) {
                    out.items.push_back(std::move(video));
                }
            }
        }
    }
    youtube::SearchFilters filters;
    filters.type = youtube::SearchFilters::Type::Short;
    filters.upload = round % 2 == 0 ? youtube::SearchFilters::Upload::Month : youtube::SearchFilters::Upload::Any;
    if (topics.empty()) {
        topics = {"trending", "funny", "science"};
    }
    static std::mt19937 random{std::random_device{}()};
    std::shuffle(topics.begin(), topics.end(), random);
    std::optional<core::Error> failure;
    for (std::size_t i = 0; i < topics.size() && i < 2; ++i) {
        auto page = session.youtube().search(topics[i], cancel, youtube::searchParams(filters));
        if (!page.ok()) {
            failure = page.error();
            continue;
        }
        for (youtube::Video& video : page.value().items) {
            if (!video.playlist && !video.isChannel && !video.live) {
                video.isShort = true;
                out.items.push_back(std::move(video));
            }
        }
    }
    if (out.items.empty() && failure) {
        return *failure;
    }
    std::shuffle(out.items.begin(), out.items.end(), random);
    return out;
}

}  // namespace

class ShortsPage::Strip : public ui::View {
public:
    explicit Strip(ShortsPage& page) : page_(page) {
        touchable = true;
        width = ui::SizeSpec::fill();
        height = ui::SizeSpec::fixed(44);
    }
    bool acceptsDrag(bool horizontal, ui::Point at, float delta) override {
        (void)at;
        (void)delta;
        return horizontal && page_.playback_ && page_.playback_->duration() > 0;
    }
    void dragStart(ui::Point at) override {
        held_ = true;
        move(at);
    }
    void dragMove(ui::Point at, ui::Point delta) override {
        (void)delta;
        move(at);
    }
    void dragEnd(ui::Point velocity) override {
        (void)velocity;
        held_ = false;
        if (page_.playback_) {
            page_.playback_->seek(static_cast<double>(part_) * page_.playback_->duration());
        }
    }
    void draw(NVGcontext* vg) const override {
        const Playback* playback = page_.playback_.get();
        const double whole = playback != nullptr ? playback->duration() : 0;
        const float part = held_ ? part_ : whole > 0 ? static_cast<float>(playback->position() / whole) : 0;
        const float thick = held_ ? 10 : 4;
        const float y = frame.height - thick - (held_ ? 6 : 0);
        nvgBeginPath(vg);
        nvgRect(vg, 0, y, frame.width, thick);
        nvgFillColor(vg, nvgRGBA(255, 255, 255, 0x50));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgRect(vg, 0, y, frame.width * std::clamp(part, 0.0f, 1.0f), thick);
        nvgFillColor(vg, held_ ? nvgRGB(0xFF, 0, 0x33) : nvgRGB(255, 255, 255));
        nvgFill(vg);
    }
    int pixel() const {
        const Playback* playback = page_.playback_.get();
        const double whole = playback != nullptr ? playback->duration() : 0;
        return whole > 0 ? static_cast<int>(playback->position() / whole * static_cast<double>(frame.width) / 2) : 0;
    }
    int drawn = -1;

private:
    void move(ui::Point at) {
        part_ = std::clamp((at.x - absoluteFrame().x) / std::max(1.0f, frame.width), 0.0f, 1.0f);
        ui::context().redrawNextFrame = true;
    }
    ShortsPage& page_;
    float part_ = 0;
    bool held_ = false;
};

ShortsPage* ShortsPage::active() { return gActive; }

ShortsPage::ShortsPage(AppSession& session, Queue queue, std::size_t index, bool tab)
    : ShellScreen(session), index_(index), tab_(tab) {
    name = "shorts";
    hidesHints = true;
    touchable = true;
    enterRise = 0;
    if (queue) {
        videos_ = *queue;
    }
    before_ = add<ui::ImageView>();
    poster_ = add<ui::ImageView>();
    after_ = add<ui::ImageView>();
    overlay_ = add<ui::Box>(ui::Axis::Column);
    overlay_->gap = 14;
    auto* owner = overlay_->add<ui::Box>(ui::Axis::Row);
    owner->crossAlign = ui::CrossAlign::Center;
    owner->gap = 14;
    owner->width = ui::SizeSpec::fill();
    avatar_ = owner->add<Avatar>(58.0f);
    const auto channel = [this] {
        if (playback_ && !playback_->channelId().empty()) {
            openChannelPage(session_, playback_->channelId(), playback_->channelName());
        }
    };
    avatar_->onPress = channel;
    auto* name = owner->add<Tap>(channel);
    channel_ = name->add<ui::Label>("", text(24, ui::FontWeight::SemiBold));
    channel_->color = kWhite;
    subscribe_ = owner->add<Chip>("Subscribe", [this] {
        if (playback_) {
            playback_->toggleSubscription();
        }
    });
    subscribe_->cornerRadius = 28;
    subscribe_->height = ui::SizeSpec::fixed(54);
    title_ = overlay_->add<ui::Label>("", text(24));
    title_->maxLines = 2;
    title_->width = ui::SizeSpec::fill();
    title_->color = kWhite;

    actions_ = add<ui::Box>(ui::Axis::Column);
    actions_->crossAlign = ui::CrossAlign::Center;
    actions_->gap = 2;
    const auto action = [this](const std::string& icon, const std::string& label, std::function<void()> press,
                               ui::Label** text_) {
        auto* tap = actions_->add<IconTap>(icon, std::move(press), 42.0f, 80.0f);
        tap->color = kWhite;
        tap->plate = ui::Color{0, 0, 0, 0x50};
        auto* under = actions_->add<ui::Label>(label, text(18, ui::FontWeight::SemiBold));
        under->color = kWhite;
        under->background = ui::Color{0, 0, 0, 0x50};
        under->cornerRadius = 8;
        under->padding = {1, 7, 1, 7};
        under->margin = {4, 0, 14, 0};
        if (text_ != nullptr) {
            *text_ = under;
        }
        return tap;
    };
    like_ = action("thumb_up", "Like", [this] {
        if (playback_) {
            playback_->rate(true);
        }
    }, &likes_);
    dislike_ = action("thumb_down", "Dislike", [this] {
        if (playback_) {
            playback_->rate(false);
        }
    }, &dislikes_);
    action("comment", "Comments", [this] { comments(); }, nullptr);
    action("share", "Share", [this] {
        if (playback_) {
            share("https://www.youtube.com/shorts/" + playback_->id(), playback_->title());
        }
    }, nullptr);
    action("more_vert", "More", [this] {
        if (!playback_) {
            return;
        }
        youtube::Video video = playback_->request().video;
        video.channelId = playback_->channelId();
        video.channelName = playback_->channelName();
        std::vector<MenuItem> first;
        first.push_back({"description", "Description", [this] {
                             if (!playback_) {
                                 return;
                             }
                             openSheet("Description", makeDescriptionPanel(session_, *playback_, [this](double at) { seekTo(at); }, {}), 0.72f);
                         }});
        first.push_back({"playlist_play", "Open in full player", [this, video] {
                             youtube::Video plain = video;
                             plain.isShort = false;
                             play(session_, plain);
                         }});
        first.push_back({"speed", "Speed", [this] {
                             std::vector<MenuItem> items;
                             for (const double speed : speeds()) {
                                 items.push_back({"", speed == 1 ? "Normal" : speedText(speed), [this, speed] {
                                     if (playback_) {
                                         playback_->setSpeed(speed, false);
                                     }
                                 }});
                             }
                             openMenu("Speed", std::move(items));
                         }});
        videoMenu(session_, video, std::move(first));
    }, nullptr);

    top_ = add<ui::Box>(ui::Axis::Row);
    top_->crossAlign = ui::CrossAlign::Center;
    if (!tab_) {
        auto* back = top_->add<IconTap>("arrow_back", [] {
            if (ui::Application* app = ui::Application::current()) {
                app->backPressed();
            }
        }, 42.0f, 80.0f);
        back->color = kWhite;
    }
    auto* space = top_->add<ui::View>();
    space->width = ui::SizeSpec::fill();
    auto* search = top_->add<IconTap>("search", [this] { openSearchPage(session_); }, 42.0f, 80.0f);
    search->color = kWhite;
    search->plate = ui::Color{0, 0, 0, 0x50};

    message_ = add<ui::Label>("", text(25));
    message_->maxLines = 5;
    message_->align = ui::TextAlign::Center;
    message_->color = kWhite;
    message_->background = ui::Color{0, 0, 0, 0xA0};
    message_->cornerRadius = 16;
    message_->padding = {16, 24, 16, 24};
    retry_ = add<Chip>("Try again", [this] {
        session_.youtube().forgetBlocks();
        if (playback_ && playback_->error()) {
            playback_->retry();
        } else {
            load(false);
        }
        info();
    });
    retry_->visible = false;
    retry_->paint(kWhite, {0x0F, 0x0F, 0x0F, 0xFF});
    strip_ = add<Strip>(*this);
    overlay_->visible = actions_->visible = false;
}

ShortsPage::~ShortsPage() {
    if (ui::Application* app = ui::Application::current()) {
        app->cancelTimers(this);
    }
    setActive(false);
}

void ShortsPage::onShow() {
    if (!tab_) {
        setActive(true);
    }
}

void ShortsPage::onHide() {
    if (!tab_) {
        setActive(false);
    }
}

void ShortsPage::setActive(bool active) {
    ui::Application* app = ui::Application::current();
    if (active == active_ || app == nullptr) {
        return;
    }
    active_ = active;
    platform::bridge::send("sound", {}, {}, active ? 1 : 0);
    if (!active) {
        if (gActive == this) {
            gActive = nullptr;
        }
        if (app->videoSource() == this) {
            app->setVideoSource(nullptr);
        }
        playback_.reset();
        return;
    }
    closePlayer();
    if (gActive != nullptr) {
        gActive->setActive(false);
    }
    gActive = this;
    app->setVideoSource(this);
    if (videos_.empty()) {
        load(false);
    } else {
        show(std::min(index_, videos_.size() - 1));
    }
    syncBars();
}

void ShortsPage::suspend() {
    if (playback_ && playback_->playing()) {
        playback_->setPaused(true);
        info();
    }
}

void ShortsPage::refresh() {
    playback_.reset();
    videos_.clear();
    index_ = 0;
    round_ = 0;
    load(false);
}

void ShortsPage::load(bool more) {
    if (loading_) {
        return;
    }
    loading_ = true;
    if (!more) {
        message_->setText({});
        message_->visible = false;
        retry_->visible = false;
        markDirty();
    }
    AppSession* session = &session_;
    const int round = round_++;
    std::vector<std::string> topics = homeTopics(session_);
    for (const std::string& term : session_.settings().recentSearches) {
        topics.push_back(term);
    }
    const core::CancelToken cancel = token_;
    run<core::Result<youtube::VideoPage>>(
        [session, round, topics, cancel] { return shortsFor(*session, round, topics, cancel); },
        [this](core::Result<youtube::VideoPage> page) {
            loading_ = false;
            if (!page.ok()) {
                if (videos_.empty()) {
                    message_->setText(errorText(page.error()));
                    message_->visible = true;
                    retry_->visible = true;
                    markDirty();
                }
                return;
            }
            const bool first = videos_.empty();
            std::set<std::string> known;
            for (const youtube::Video& video : videos_) {
                known.insert(video.id);
            }
            for (youtube::Video& video : page.value().items) {
                if (known.insert(video.id).second) {
                    videos_.push_back(std::move(video));
                }
            }
            if (first && active_ && !videos_.empty()) {
                show(0);
            } else {
                info();
            }
        });
}

float ShortsPage::area() const {
    const ui::Application* app = ui::Application::current();
    const float dock = app != nullptr && app->dock() != nullptr && dockWanted() ? dockHeight() : 0;
    return ui::viewport().size.height - dock;
}

void ShortsPage::show(std::size_t index) {
    index_ = index;
    offset_ = 0;
    moving_ = false;
    ++visited_;
    PlayRequest request;
    request.video = videos_[index];
    request.shorts = true;
    playback_.reset();
    playback_ = std::make_unique<Playback>(session_, std::move(request));
    playback_->onInfo = [this] { info(); };
    playback_->onFailed = [this] { info(); };
    playback_->begin();
    poster_->setUrl(upright(videos_[index]), videos_[index].thumbnail);
    before_->setUrl(index > 0 ? upright(videos_[index - 1]) : std::string(), index > 0 ? videos_[index - 1].thumbnail : std::string());
    after_->setUrl(index + 1 < videos_.size() ? upright(videos_[index + 1]) : std::string(),
                   index + 1 < videos_.size() ? videos_[index + 1].thumbnail : std::string());
    info();
    if (index + 4 >= videos_.size() && (tab_ || visited_ > 1)) {
        load(true);
    }
    if (ui::Application* app = ui::Application::current()) {
        app->cancelTimers(this);
        app->after(900, static_cast<const void*>(this), [this] { prefetch(); });
    }
}

void ShortsPage::prefetch() {
    if (index_ + 1 >= videos_.size()) {
        return;
    }
    AppSession* session = &session_;
    const std::string id = videos_[index_ + 1].id;
    const int height = std::min(1080, qualityLimit(session_));
    const std::string invidious = session_.settings().invidious;
    const core::CancelToken cancel = token_;
    run<bool>(
        [session, id, height, invidious, cancel] {
            youtube::StreamPreference wanted;
            wanted.maxHeight = height;
            wanted.codecs = {youtube::VideoCodec::H264, youtube::VideoCodec::Vp9, youtube::VideoCodec::Av1};
            wanted.preferHighFps = true;
            return session->youtube().streams(id, wanted, invidious, cancel).ok();
        },
        [](bool) {});
}

void ShortsPage::info() {
    const bool shown = playback_ != nullptr;
    overlay_->visible = actions_->visible = shown;
    strip_->visible = shown;
    if (!shown) {
        return;
    }
    title_->setText(playback_->title());
    channel_->setText(playback_->channelName());
    avatar_->show(playback_->channelName(), playback_->channelAvatar());
    const bool subscribed = playback_->subscribed();
    subscribe_->visible = !playback_->channelId().empty();
    subscribe_->setLabel(subscribed ? "Subscribed" : "Subscribe");
    if (subscribed) {
        subscribe_->paint({0, 0, 0, 0x70}, kWhite);
    } else {
        subscribe_->paint(kWhite, {0x0F, 0x0F, 0x0F, 0xFF});
    }
    const std::string likes = playback_->likesText();
    likes_->setText(likes.empty() ? "Like" : likes);
    dislikes_->setText(playback_->votes() ? compactCount(playback_->votes()->dislikes) : "Dislike");
    const ui::Color on{0x3E, 0xA6, 0xFF, 0xFF};
    like_->color = playback_->rating() == youtube::Rating::Like ? on : kWhite;
    dislike_->color = playback_->rating() == youtube::Rating::Dislike ? on : kWhite;
    if (playback_->error()) {
        const core::Error& error = *playback_->error();
        message_->setText(error.kind == core::ErrorKind::Server && !error.message.empty() ? error.message : errorText(error));
        retry_->visible = true;
        const bool itsOwn = error.kind == core::ErrorKind::Server || error.kind == core::ErrorKind::NotFound ||
                            error.kind == core::ErrorKind::AgeRestricted;
        if (itsOwn && index_ + 1 < videos_.size() && !moving_) {
            if (ui::Application* app = ui::Application::current()) {
                app->after(1200, static_cast<const void*>(this), [this, failed = index_] {
                    if (index_ == failed && playback_ && playback_->error()) {
                        settle(1);
                    }
                });
            }
        }
    } else {
        message_->setText({});
        retry_->visible = false;
    }
    message_->visible = !message_->text().empty();
    markDirty();
}

void ShortsPage::layout(ui::TextMetrics& metrics) {
    const float w = frame.width;
    const float h = area();
    const ui::Insets safe = ui::viewport().safe;
    const float side = std::max(0.0f, (w - h * 9 / 16) / 2);
    const float wide = w - 2 * side;
    poster_->place({side, 0, wide, h}, metrics);
    before_->place({side, -h, wide, h}, metrics);
    after_->place({side, h, wide, h}, metrics);
    top_->place({safe.left + 6, safe.top + 6, w - safe.left - safe.right - 12, 80}, metrics);
    const float actionsHeight = ui::resolveSize(*actions_, {128, h}, metrics).height;
    const float actionsX = side > 0 ? w - side + 10 : w - 124;
    actions_->place({actionsX, h - actionsHeight - 40, 120, actionsHeight}, metrics);
    const float overlayWidth = side > 0 ? wide - 24 : w - 124 - 20;
    const float overlayHeight = ui::resolveSize(*overlay_, {overlayWidth, h}, metrics).height;
    overlay_->place({side + kSide, h - overlayHeight - 34, overlayWidth - kSide, overlayHeight}, metrics);
    strip_->place({side, h - 44, wide, 44}, metrics);
    const float messageHeight = ui::resolveSize(*message_, {w - 100, h}, metrics).height;
    message_->place({50, h * 0.42f, w - 100, messageHeight}, metrics);
    const ui::Size chip = ui::resolveSize(*retry_, {w, 60}, metrics);
    retry_->place({(w - chip.width) / 2, h * 0.42f + messageHeight + 24, chip.width, 60}, metrics);
}

platform::VideoLayer ShortsPage::videoLayer() const {
    platform::VideoLayer layer;
    if (!playback_) {
        layer.placed = true;
        layer.width01 = layer.height01 = 0;
        return layer;
    }
    layer = playback_->picture();
    const ui::Size size = ui::viewport().size;
    const float h = area();
    layer.placed = true;
    layer.top = offset_ / size.height;
    layer.height01 = h / size.height;
    const float aspect = playback_->aspect();
    const float mine = size.width / h;
    layer.fit = aspect < mine * 1.35f && aspect > mine * 0.8f ? platform::VideoFit::Fill : platform::VideoFit::Fit;
    return layer;
}

bool ShortsPage::renderVideo() {
    const bool fresh = playback_ && playback_->render();
    const bool poster = !playback_ || !playback_->hasPicture();
    if (poster_->visible != poster) {
        poster_->visible = poster;
        markDirty();
    }
    if (offset_ != shownOffset_) {
        shownOffset_ = offset_;
        ui::context().redrawNextFrame = true;
    }
    const int pixel = strip_->pixel();
    if (pixel != strip_->drawn) {
        strip_->drawn = pixel;
        ui::context().redrawNextFrame = true;
    }
    const double t = ui::context().timeMs;
    if (t - heartAt_ < 800 || t - flashAt_ < 500 || (!playback_ && loading_) || (playback_ && playback_->buffering())) {
        ui::context().redrawNextFrame = true;
    }
    return fresh;
}

bool ShortsPage::onTap(ui::Point at) {
    if (!playback_) {
        return true;
    }
    const double t = ui::context().timeMs;
    if (t - lastTapAt_ < 280) {
        heartAt_ = t;
        heart_ = at;
        lastTapAt_ = -1000;
        if (playback_->paused()) {
            playback_->setPaused(false);
        }
        if (playback_->rating() != youtube::Rating::Like) {
            playback_->rate(true);
        }
        return true;
    }
    lastTapAt_ = t;
    playback_->setPaused(playback_->playing());
    flashAt_ = t;
    return true;
}

bool ShortsPage::onLongPress(ui::Point at) {
    (void)at;
    if (!playback_ || !playback_->playing()) {
        return false;
    }
    fast_ = true;
    playback_->setSpeed(2.0, false);
    markDirty();
    return true;
}

void ShortsPage::onLongPressEnd() {
    fast_ = false;
    if (playback_) {
        playback_->setSpeed(1.0, false);
    }
    markDirty();
}

bool ShortsPage::acceptsDrag(bool horizontal, ui::Point at, float delta) {
    (void)at;
    if (horizontal) {
        if (delta < 0 && playback_ && !playback_->channelId().empty()) {
            openChannelPage(session_, playback_->channelId(), playback_->channelName());
        }
        return false;
    }
    return !videos_.empty() && !moving_;
}

void ShortsPage::dragStart(ui::Point at) { (void)at; }

void ShortsPage::dragMove(ui::Point at, ui::Point delta) {
    (void)at;
    const bool blocked = (offset_ + delta.y > 0 && index_ == 0) || (offset_ + delta.y < 0 && index_ + 1 >= videos_.size());
    offset_ += blocked ? delta.y * 0.3f : delta.y;
}

void ShortsPage::dragEnd(ui::Point velocity) {
    const float h = area();
    if (offset_ > h * 0.12f && index_ == 0 && tab_) {
        offset_ = 0;
        refresh();
        return;
    }
    if ((offset_ < -h * 0.22f || velocity.y < -500) && offset_ < 0 && index_ + 1 < videos_.size()) {
        settle(1);
    } else if ((offset_ > h * 0.22f || velocity.y > 500) && offset_ > 0 && index_ > 0) {
        settle(-1);
    } else {
        settle(0);
    }
}

void ShortsPage::settle(int direction) {
    ui::Application* app = ui::Application::current();
    if (app == nullptr || ui::context().animator == nullptr) {
        return;
    }
    const float goal = direction == 0 ? 0 : direction > 0 ? -area() : area();
    moving_ = direction != 0;
    ui::context().animator->animate(&offset_, goal, 200, ui::Easing::EaseOutCubic, this);
    if (direction != 0) {
        app->after(205, static_cast<const void*>(this), [this, direction] {
            if (active_) {
                show(static_cast<std::size_t>(static_cast<long long>(index_) + direction));
            }
        });
    }
}

void ShortsPage::seekTo(double seconds) {
    if (playback_) {
        playback_->seek(seconds);
    }
}

void ShortsPage::comments() {
    if (!playback_ || !playback_->page()) {
        toast("Still loading");
        return;
    }
    if (playback_->page()->commentsContinuation.empty()) {
        toast("Comments are turned off");
        return;
    }
    openSheet("Comments", makeCommentsPanel(session_, commentsOf(*playback_), [this](double at) { seekTo(at); }), 0.68f);
}

void ShortsPage::draw(NVGcontext* vg) const {
    const float h = area();
    const float w = frame.width;
    const auto place = [&](const ui::View* view, float shift) {
        nvgSave(vg);
        nvgTranslate(vg, view->frame.x, view->frame.y + shift);
        view->draw(vg);
        nvgRestore(vg);
    };
    nvgSave(vg);
    nvgIntersectScissor(vg, 0, 0, w, h);
    if (poster_->visible) {
        place(poster_, offset_);
    }
    if (offset_ > 0) {
        place(before_, offset_);
    } else if (offset_ < 0) {
        place(after_, offset_);
    }
    if (playback_) {
        const int across = static_cast<int>(w);
        ui::drawVerticalFade(vg, 0, h - 380 + offset_, across, 380, 380, ui::Color{0, 0, 0, 255}, 0, 0xA8);
    }
    for (const ui::View* view : {static_cast<const ui::View*>(overlay_), static_cast<const ui::View*>(actions_),
                                 static_cast<const ui::View*>(strip_), static_cast<const ui::View*>(message_),
                                 static_cast<const ui::View*>(retry_)}) {
        if (view->visible) {
            place(view, offset_);
        }
    }
    nvgRestore(vg);
    place(top_, 0);
    const double t = ui::context().timeMs;
    if (!playback_ || (playback_->buffering() && !playback_->error())) {
        if (loading_ || playback_) {
            const float turn = static_cast<float>(std::fmod(t / 170.0, 6.2831853));
            nvgBeginPath(vg);
            nvgArc(vg, w / 2, h / 2 + offset_, 32, turn, turn + 4.4f, NVG_CW);
            nvgStrokeColor(vg, nvgRGBA(255, 255, 255, 0xD0));
            nvgStrokeWidth(vg, 6);
            nvgStroke(vg);
        }
    } else if (playback_->paused() || t - flashAt_ < 400) {
        const float fade = playback_->paused() ? 1 : 1 - static_cast<float>((t - flashAt_) / 400);
        nvgBeginPath(vg);
        nvgCircle(vg, w / 2, h / 2, 62);
        nvgFillColor(vg, nvgRGBA(0, 0, 0, static_cast<unsigned char>(0x70 * fade)));
        nvgFill(vg);
        drawIcon(vg, playback_->paused() ? "play_arrow" : "pause", w / 2 - 40, h / 2 - 40, 80,
                 ui::withAlpha(kWhite, static_cast<std::uint8_t>(230 * fade)));
    }
    if (t - heartAt_ < 700) {
        const float age = static_cast<float>((t - heartAt_) / 700);
        const float size = 90 + 80 * age;
        drawIcon(vg, "favorite", heart_.x - size / 2, heart_.y - size / 2 - 60 * age, size,
                 ui::Color{0xFF, 0x20, 0x40, static_cast<std::uint8_t>(255 * (1 - age))});
    }
    if (fast_) {
        nvgFontFace(vg, ui::fontFace(ui::FontWeight::SemiBold));
        nvgFontSize(vg, 26);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgText(vg, w / 2, ui::viewport().safe.top + 60, "2x", nullptr);
    }
}

std::unique_ptr<ShellScreen> makeShortsPage(AppSession& session, Queue queue, std::size_t index, bool tab) {
    return std::make_unique<ShortsPage>(session, std::move(queue), index, tab);
}

void openShortsAt(AppSession& session, Queue queue, std::size_t index) {
    if (ui::Application* app = ui::Application::current(); app != nullptr && queue && !queue->empty()) {
        app->push(std::make_unique<ShortsPage>(session, std::move(queue), index, false));
    }
}

void leaveShorts() {
    ui::Application* app = ui::Application::current();
    if (app == nullptr) {
        return;
    }
    if (dynamic_cast<ShortsPage*>(app->top()) != nullptr) {
        app->pop();
    }
    if (app->depth() == 1 && currentMainTab() == MainTab::Shorts) {
        openMainTab(MainTab::Home);
    }
}

void stopShorts() {
    if (ShortsPage* page = ShortsPage::active()) {
        page->setActive(false);
    }
}

}  // namespace playtube::app::phone
