#include "app/phone/watch.hpp"

#include <nanovg.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include "app/phone/panels.hpp"
#include "app/shell/chrome.hpp"
#include "core/log.hpp"
#include "core/utf.hpp"
#include "platform/android/bridge.hpp"
#include "platform/platform.hpp"
#include "ui/draw.hpp"
#include "ui/list.hpp"

namespace playtube::app::phone {

namespace bridge = platform::bridge;

namespace {

Watch* gWatch = nullptr;

constexpr float kNextMs = 8000;

float mix(float a, float b, float t) { return a + (b - a) * t; }

}  // namespace

class Watch::Page : public ui::View {
public:
    float hole = 0;
    bool solid = false;
    float fade = 1;
    void draw(NVGcontext* vg) const override {
        const ui::Color back = ui::theme().background;
        if (solid) {
            nvgBeginPath(vg);
            nvgRect(vg, 0, 0, frame.width, hole);
            nvgFillColor(vg, nvgRGB(0, 0, 0));
            nvgFill(vg);
        }
        nvgBeginPath(vg);
        nvgRect(vg, 0, hole, frame.width, frame.height - hole);
        nvgFillColor(vg, nvgRGB(back.r, back.g, back.b));
        nvgFill(vg);
        drawChildren(vg);
    }

protected:
    void layout(ui::TextMetrics& metrics) override {
        for (const auto& child : children()) {
            child->place({0, hole, frame.width, std::max(0.0f, frame.height - hole)}, metrics);
        }
    }
};

class Watch::Details : public ui::Box {
public:
    explicit Details(Watch& watch) : ui::Box(ui::Axis::Column), watch_(watch) {
        width = ui::SizeSpec::fill();
        auto* heading = add<Tap>([this] { watch_.openDescription(); }, ui::Axis::Column);
        heading->crossAlign = ui::CrossAlign::Start;
        heading->width = ui::SizeSpec::fill();
        heading->padding = {30, kSide, 8, kSide};
        heading->gap = 8;
        title_ = heading->add<ui::Label>("", text(30, ui::FontWeight::SemiBold));
        title_->maxLines = 2;
        title_->width = ui::SizeSpec::fill();
        meta_ = heading->add<ui::Label>("", text(kMetaSize));
        meta_->width = ui::SizeSpec::fill();
        meta_->color = ui::theme().textSecondary;

        auto* owner = add<Tap>([this] {
            if (Playback* playback = watch_.playback(); playback != nullptr && !playback->channelId().empty()) {
                const std::string id = playback->channelId();
                const std::string name = playback->channelName();
                AppSession* session = &watch_.session();
                watch_.setMini(true);
                openChannelPage(*session, id, name);
            }
        });
        owner->width = ui::SizeSpec::fill();
        owner->padding = {12, kSide, 12, kSide};
        owner->gap = 16;
        avatar_ = owner->add<Avatar>(66.0f);
        auto* names = owner->add<ui::Box>(ui::Axis::Column);
        names->width = ui::SizeSpec::fill();
        names->gap = 2;
        channel_ = names->add<ui::Label>("", text(25, ui::FontWeight::SemiBold));
        channel_->width = ui::SizeSpec::fill();
        subscribers_ = names->add<ui::Label>("", text(20));
        subscribers_->width = ui::SizeSpec::fill();
        subscribers_->color = ui::theme().textSecondary;
        bell_ = owner->add<IconTap>("notifications_none", [this] {
            if (Playback* playback = watch_.playback()) {
                chooseBell(watch_.session(), playback->channelId());
            }
        }, 38.0f, 64.0f);
        subscribe_ = owner->add<Chip>("Subscribe", [this] {
            Playback* playback = watch_.playback();
            if (playback == nullptr) {
                return;
            }
            if (playback->subscribed()) {
                openConfirm("Unsubscribe from " + playback->channelName() + "?", {}, "Unsubscribe", [this] {
                    if (Playback* now = watch_.playback()) {
                        now->toggleSubscription();
                    }
                });
                return;
            }
            playback->toggleSubscription();
        });
        subscribe_->cornerRadius = 30;

        auto* row = add<HScroll>();
        row->margin = {6, 0, 14, 0};
        like_ = row->row()->add<Chip>("Like", [this] { withPlayback(&Playback::rate, true); }, "thumb_up_off_alt");
        dislike_ = row->row()->add<Chip>("Dislike", [this] { withPlayback(&Playback::rate, false); }, "thumb_down_off_alt");
        row->row()->add<Chip>("Share", [this] {
            if (Playback* playback = watch_.playback()) {
                youtube::Video video = playback->request().video;
                video.title = playback->title();
                shareVideo(video);
            }
        }, "share");
        row->row()->add<Chip>("Save", [this] {
            if (Playback* playback = watch_.playback()) {
                saveToPlaylist(watch_.session(), playback->id());
            }
        }, "playlist_add");
        download_ = row->row()->add<Chip>("Download", [this] {
            if (Playback* playback = watch_.playback()) {
                playback->download();
            }
        }, "file_download");
        row->row()->add<Chip>("Pop out", [] { bridge::send("pip", {}, {}, 1); }, "picture_in_picture_alt");
        row->row()->add<Chip>("Transcript", [this] { watch_.openTranscript(); }, "article");
        for (const auto& child : row->row()->children()) {
            child->cornerRadius = 30;
        }

        queue_ = add<Tap>([this] { watch_.showQueue(); });
        queue_->background = faint();
        queue_->width = ui::SizeSpec::fill();
        queue_->cornerRadius = 18;
        queue_->margin = {0, kSide, 16, kSide};
        queue_->padding = {16, 18, 16, 20};
        queue_->gap = 16;
        queue_->add<IconPicture>("playlist_play", 40.0f);
        queueText_ = queue_->add<ui::Label>("", text(23));
        queueText_->width = ui::SizeSpec::fill();
        queueText_->maxLines = 2;
        queue_->add<IconPicture>("expand_more", 36.0f);

        comments_ = add<Tap>([this] {
            if (Playback* playback = watch_.playback(); playback != nullptr && playback->live()) {
                watch_.openChat();
            } else {
                watch_.openComments();
            }
        });
        comments_->background = faint();
        comments_->width = ui::SizeSpec::fill();
        comments_->cornerRadius = 18;
        comments_->margin = {0, kSide, 18, kSide};
        comments_->padding = {20, 18, 20, 20};
        comments_->gap = 16;
        commentsText_ = comments_->add<ui::Label>("Comments", text(24, ui::FontWeight::SemiBold));
        commentsText_->width = ui::SizeSpec::fill();
        comments_->add<IconPicture>("expand_more", 36.0f);

        filters_ = add<HScroll>();
        filters_->margin = {0, 0, 16, 0};
        for (const char* name : {"All", "From this channel", "Unwatched"}) {
            filters_->row()->add<Chip>(name, [this, index = filters_->row()->children().size()] { choose(index); });
        }
        choose(0);
    }

    void choose(std::size_t index) {
        filter_ = index;
        const auto& chips = filters_->row()->children();
        for (std::size_t i = 0; i < chips.size(); ++i) {
            static_cast<Chip*>(chips[i].get())->setSelected(i == index);
        }
        if (watch_.feed_ == nullptr) {
            return;
        }
        Playback* playback = watch_.playback();
        const std::string name = playback != nullptr ? playback->channelName() : std::string();
        AppSession* session = &watch_.session();
        if (index == 1) {
            watch_.feed_->filter([name](const youtube::Video& video) { return core::withoutEmoji(video.channelName) == name; });
        } else if (index == 2) {
            watch_.feed_->filter([session](const youtube::Video& video) { return session->progress().percent(video.id) < 0; });
        } else {
            watch_.feed_->filter({});
        }
    }

    void refresh() {
        Playback* playback = watch_.playback();
        if (playback == nullptr) {
            return;
        }
        title_->setText(playback->title());
        std::string meta;
        const auto add = [&meta](const std::string& part) {
            if (!part.empty()) {
                meta += (meta.empty() ? "" : " \xC2\xB7 ") + part;
            }
        };
        const youtube::Video& video = playback->request().video;
        add(playback->page() && !playback->page()->viewsText.empty() ? playback->page()->viewsText : video.viewsText);
        add(playback->page() && !playback->page()->dateText.empty() ? playback->page()->dateText : video.publishedText);
        meta += meta.empty() ? "...more" : "  ...more";
        meta_->setText(meta);
        channel_->setText(playback->channelName());
        avatar_->show(playback->channelName(), playback->channelAvatar());
        subscribers_->setText(playback->page() ? playback->page()->owner.subscribersText : std::string());
        const bool subscribed = playback->subscribed();
        subscribe_->visible = !playback->channelId().empty();
        subscribe_->setLabel(subscribed ? "Subscribed" : "Subscribe");
        subscribe_->setSelected(!subscribed);
        bell_->visible = subscribed && watch_.session().account().signedIn();
        const std::string likes = playback->likesText();
        like_->setLabel(likes.empty() ? "Like" : likes);
        like_->setIcon(playback->rating() == youtube::Rating::Like ? "thumb_up" : "thumb_up_off_alt");
        dislike_->setLabel(playback->votes() ? compactCount(playback->votes()->dislikes) : "Dislike");
        dislike_->setIcon(playback->rating() == youtube::Rating::Dislike ? "thumb_down" : "thumb_down_off_alt");
        const auto download = watch_.session().downloads().find(playback->id());
        std::string label = "Download";
        if (download) {
            label = download->state == DownloadState::Done     ? "Downloaded"
                    : download->state == DownloadState::Failed ? "Download failed"
                    : download->state == DownloadState::Paused ? "Paused"
                                                               : std::to_string(download->percent()) + "%";
        }
        download_->setLabel(label);
        download_->setIcon(download && download->state == DownloadState::Done ? "download_done" : "file_download");
        const PlayRequest& request = playback->request();
        const std::size_t waiting = watch_.session().watchQueue().size();
        queue_->visible = request.queue != nullptr || waiting > 0;
        if (request.queue != nullptr) {
            queueText_->setText("Playlist " + std::to_string(request.index + 1) + " / " + std::to_string(request.queue->size()) +
                                "\nNext: " + watch_.nextTitle());
        } else {
            queueText_->setText("Queue \xC2\xB7 " + std::to_string(waiting) + "\nNext: " + watch_.nextTitle());
        }
        const bool chat = playback->live();
        comments_->visible = !chat || (playback->page() && !playback->page()->liveChat.empty());
        const bool off = playback->page() && playback->page()->commentsContinuation.empty();
        std::string words = chat ? "Live chat" : off ? "Comments are turned off" : "Comments";
        if (!chat && !off && playback->page() && !playback->page()->commentsCountText.empty()) {
            words += "  " + playback->page()->commentsCountText;
        }
        commentsText_->setText(words);
        markDirty();
    }

private:
    void withPlayback(void (Playback::*call)(bool), bool value) {
        if (Playback* playback = watch_.playback()) {
            (playback->*call)(value);
        }
    }

    Watch& watch_;
    ui::Label* title_;
    ui::Label* meta_;
    Avatar* avatar_;
    ui::Label* channel_;
    ui::Label* subscribers_;
    IconTap* bell_;
    Chip* subscribe_;
    Chip* like_;
    Chip* dislike_;
    Chip* download_;
    Tap* queue_;
    ui::Label* queueText_;
    Tap* comments_;
    ui::Label* commentsText_;
    HScroll* filters_;
    std::size_t filter_ = 0;
};

class Watch::MiniBar : public ui::Box {
public:
    explicit MiniBar(Watch& watch) : ui::Box(ui::Axis::Row), watch_(watch) {
        touchable = true;
        focusable = true;
        drawsOwnFocus = true;
        quietPress = true;
        crossAlign = ui::CrossAlign::Center;
        background = raised();
        gap = 16;
        picture_ = add<ui::ImageView>();
        auto* texts = add<ui::Box>(ui::Axis::Column);
        texts->width = ui::SizeSpec::fill();
        texts->gap = 3;
        title_ = texts->add<ui::Label>("", text(23, ui::FontWeight::SemiBold));
        title_->width = ui::SizeSpec::fill();
        channel_ = texts->add<ui::Label>("", text(20));
        channel_->width = ui::SizeSpec::fill();
        channel_->color = ui::theme().textSecondary;
        play_ = add<IconTap>("pause", [this] {
            if (Playback* playback = watch_.playback()) {
                playback->setPaused(playback->playing());
            }
        }, 46.0f, 78.0f);
        add<IconTap>("skip_next", [this] { watch_.playNext(); }, 42.0f, 70.0f);
        add<IconTap>("close", [] { closePlayer(); }, 40.0f, 74.0f);
    }

    void refresh() {
        Playback* playback = watch_.playback();
        if (playback == nullptr) {
            return;
        }
        title_->setText(playback->title());
        channel_->setText(playback->channelName());
        picture_->setUrl(playback->thumbnail());
        play_->setIcon(playback->ended() ? "replay" : playback->playing() ? "pause" : "play_arrow");
        markDirty();
    }

    void setPicture(ui::Rect rect) {
        padding = {0, 4, 0, rect.x - frame.x};
        picture_->width = ui::SizeSpec::fixed(rect.width);
        picture_->height = ui::SizeSpec::fixed(rect.height);
    }

    void progress() {
        const Playback* playback = watch_.playback();
        const double whole = playback != nullptr ? playback->duration() : 0;
        const float part = whole > 0 ? static_cast<float>(playback->position() / whole) : 0;
        const int pixel = static_cast<int>(part * frame.width);
        if (pixel != pixel_) {
            pixel_ = pixel;
            ui::context().redrawNextFrame = true;
        }
    }

    bool onTap(ui::Point at) override {
        (void)at;
        watch_.setMini(false);
        return true;
    }
    bool acceptsDrag(bool horizontal, ui::Point at, float delta) override {
        (void)at;
        (void)delta;
        sideways_ = horizontal;
        return true;
    }
    void dragStart(ui::Point at) override {
        (void)at;
        moved_ = 0;
    }
    void dragMove(ui::Point at, ui::Point delta) override {
        (void)at;
        moved_ += sideways_ ? delta.x : delta.y;
        if (sideways_) {
            opacity = std::clamp(1 - static_cast<float>(std::fabs(static_cast<double>(moved_))) / (frame.width * 0.7f), 0.2f, 1.0f);
            ui::context().redrawNextFrame = true;
        }
    }
    void dragEnd(ui::Point velocity) override {
        opacity = 1;
        ui::context().redrawNextFrame = true;
        if (sideways_) {
            if (std::fabs(static_cast<double>(moved_)) > static_cast<double>(frame.width) * 0.35 ||
                std::fabs(static_cast<double>(velocity.x)) > 1400) {
                if (ui::Application* app = ui::Application::current()) {
                    app->mainQueue().post([] { closePlayer(); });
                }
            }
        } else if (moved_ < -50 || velocity.y < -500) {
            watch_.setMini(false);
        } else if (moved_ > 60 || velocity.y > 900) {
            if (ui::Application* app = ui::Application::current()) {
                app->mainQueue().post([] { closePlayer(); });
            }
        }
    }
    void draw(NVGcontext* vg) const override {
        drawBackground(vg);
        drawChildren(vg);
        nvgBeginPath(vg);
        nvgRect(vg, 0, frame.height - 4, frame.width, 4);
        nvgFillColor(vg, ui::nvgColor(faint()));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgRect(vg, 0, frame.height - 4, static_cast<float>(pixel_), 4);
        nvgFillColor(vg, nvgRGB(0xFF, 0, 0x33));
        nvgFill(vg);
    }

private:
    Watch& watch_;
    ui::ImageView* picture_;
    ui::Label* title_;
    ui::Label* channel_;
    IconTap* play_;
    int pixel_ = 0;
    float moved_ = 0;
    bool sideways_ = false;
};

Watch* Watch::current() { return gWatch; }

Watch::Watch(AppSession& session, PlayRequest request) : ShellScreen(session) {
    gWatch = this;
    name = "watch";
    hidesHints = true;
    page_ = add<Page>();
    feed_ = nullptr;
    auto details = std::make_unique<Details>(*this);
    details_ = details.get();
    feed_ = page_->add<Feed>(*this, Feed::Look::Cards);
    feed_->reserve = false;
    feed_->canRefresh = false;
    feed_->addHeader(std::move(details));
    feed_->onOpen = [this](const youtube::Video& video, std::size_t) {
        PlayRequest next;
        next.video = video;
        open(std::move(next));
    };
    poster_ = add<ui::ImageView>();
    poster_->cornerRadius = 0;
    controls_ = add<Controls>(*this);
    bar_ = add<MiniBar>(*this);
    bar_->visible = false;
    bind(platform::Action::Back, "", [this] {
        if (mini_) {
            return false;
        }
        if (controls_->locked()) {
            controls_->show(true);
            return true;
        }
        if (fullscreen()) {
            toggleFullscreen();
            return true;
        }
        setMini(true);
        return true;
    });
    playback_ = std::make_unique<Playback>(session, std::move(request));
    wire();
}

Watch::~Watch() {
    if (ui::Application* app = ui::Application::current()) {
        app->cancelTimers(this);
        if (app->videoSource() == this) {
            app->setVideoSource(nullptr);
        }
    }
    playback_.reset();
    gWatch = nullptr;
    bridge::send("playback", "stopped");
    bridge::send("orientation", "free");
}

void Watch::onShow() {
    if (ui::Application* app = ui::Application::current()) {
        app->setVideoSource(this);
    }
    playback_->begin();
    applyMode();
    drop_ = 1;
    if (ui::context().animator != nullptr) {
        ui::context().animator->animate(&drop_, 0, 240, ui::Easing::EaseOutCubic, this);
    }
    if (ui::Application* app = ui::Application::current()) {
        app->after(250, static_cast<const void*>(this), [this] {
            drop_ = 0;
            applyMode();
        });
    }
}

void Watch::onHide() {
    if (ui::Application* app = ui::Application::current(); app != nullptr && app->videoSource() == this) {
        app->setVideoSource(nullptr);
    }
}

void Watch::wire() {
    playback_->onInfo = [this] { infoChanged(); };
    playback_->onEnded = [this] { ended(); };
    playback_->onFailed = [this] { failed(); };
    playback_->setPictureNeeded(!audioOnly_ && !background_);
    pageShown_ = false;
    nextCancelled_ = false;
    nextAt_ = 0;
    sentTitle_.clear();
    sentState_ = -1;
    controls_->setMessage({}, {}, {});
    poster_->setUrl("https://i.ytimg.com/vi/" + playback_->id() + "/hq720.jpg", playback_->thumbnail());
    feed_->clear();
    details_->choose(0);
    infoChanged();
    controls_->show(true);
}

void Watch::open(PlayRequest request) {
    if (playback_ && playback_->id() == request.video.id && !playback_->error()) {
        if (request.queue) {
            playback_->setQueue(request.queue, request.index);
        }
        if (playback_->ended()) {
            playback_->replay();
        } else if (request.at >= 0) {
            playback_->seek(request.at);
        }
        infoChanged();
        setMini(false);
        return;
    }
    if (playback_) {
        PlayRequest before = playback_->request();
        before.at = -1;
        back_.push_back(std::move(before));
        if (back_.size() > 50) {
            back_.erase(back_.begin());
        }
    }
    playback_.reset();
    playback_ = std::make_unique<Playback>(session_, std::move(request));
    wire();
    playback_->begin();
    feed_->toTop();
    if (mini_ && !keepMini_) {
        setMini(false);
    }
    keepMini_ = false;
    geometryChanged();
}

void Watch::infoChanged() {
    details_->refresh();
    controls_->refresh();
    bar_->refresh();
    if (!pageShown_ && playback_->page()) {
        pageShown_ = true;
        youtube::VideoPage related;
        related.items = playback_->page()->related;
        related.continuation = playback_->page()->relatedContinuation;
        feed_->emptyText.clear();
        AppSession* session = &session_;
        feed_->show(std::move(related), [session](const std::string& token, const core::CancelToken& cancel) {
            return session->youtube().relatedMore(token, cancel);
        });
        details_->choose(0);
        details_->refresh();
    }
    if (!playback_->error() && !playback_->ended() && nextAt_ == 0 && noticed_) {
        noticed_ = false;
        controls_->setMessage({}, {}, {});
    }
    sendMedia();
    sendPlayback(true);
    markDirty();
}

void Watch::failed() {
    const auto& error = playback_->error();
    if (!error) {
        return;
    }
    noticed_ = true;
    std::string text;
    if (error->kind == core::ErrorKind::Blocked) {
        text = "YouTube is blocking this connection right now.\nTry again, or turn off the VPN.";
    } else if (error->kind == core::ErrorKind::AgeRestricted) {
        text = "This video is age restricted. It needs a signed-in account.";
    } else if (error->kind == core::ErrorKind::Server && error->httpStatus == 0 && !error->message.empty()) {
        text = error->message;
    } else {
        text = errorText(*error);
    }
    controls_->setMessage(text, "Try again", [this] {
        noticed_ = false;
        controls_->setMessage({}, {}, {});
        session_.youtube().forgetBlocks();
        playback_->retry();
    });
    const bool itsOwn = error->kind == core::ErrorKind::Server || error->kind == core::ErrorKind::NotFound ||
                        error->kind == core::ErrorKind::AgeRestricted;
    if (background_ && itsOwn && playback_->request().queue) {
        if (ui::Application* app = ui::Application::current()) {
            app->after(0, static_cast<const void*>(this), [this] { playNext(); });
        }
    }
}

std::optional<Watch::Upcoming> Watch::upcoming() const {
    if (!session_.watchQueue().empty()) {
        return Upcoming{session_.watchQueue().front(), nullptr, 0, true};
    }
    const PlayRequest& request = playback_->request();
    if (request.queue) {
        for (std::size_t i = request.index + 1; i < request.queue->size(); ++i) {
            const youtube::Video& video = (*request.queue)[i];
            if (!video.id.empty() && !video.live) {
                return Upcoming{video, request.queue, i, false};
            }
        }
        if (session_.repeat == RepeatMode::Endless && !request.queue->empty()) {
            return Upcoming{request.queue->front(), request.queue, 0, false};
        }
    }
    if (playback_->page()) {
        for (const youtube::Video& video : playback_->page()->upNext) {
            const auto& played = session_.played();
            if (!video.live && !video.isShort && std::find(played.begin(), played.end(), video.id) == played.end()) {
                return Upcoming{video, nullptr, 0, false};
            }
        }
        if (const youtube::Video* video = nextToPlay(playback_->page()->related, false, session_.played())) {
            return Upcoming{*video, nullptr, 0, false};
        }
    }
    return std::nullopt;
}

void Watch::playUpcoming(const Upcoming& next) {
    if (next.waiting && !session_.watchQueue().empty()) {
        session_.watchQueue().erase(session_.watchQueue().begin());
    }
    PlayRequest request;
    request.video = next.video;
    request.queue = next.queue;
    request.index = next.index;
    if (next.waiting) {
        request.queue = playback_->request().queue;
        request.index = playback_->request().index;
    }
    keepMini_ = mini_;
    open(std::move(request));
}

void Watch::queueChanged() {
    details_->refresh();
    controls_->refresh();
}

std::string Watch::nextTitle() const {
    const auto next = upcoming();
    return next ? core::withoutEmoji(next->video.title) : std::string("nothing");
}

bool Watch::hasPrevious() const { return !back_.empty() || (playback_->request().queue && playback_->request().index > 0); }

bool Watch::hasNext() const { return upcoming().has_value(); }

void Watch::playNext() {
    if (const auto next = upcoming()) {
        playUpcoming(*next);
    }
}

void Watch::playPrevious() {
    if (playback_->position() > 5 && !hasPrevious()) {
        playback_->seek(0);
        return;
    }
    const PlayRequest& now = playback_->request();
    keepMini_ = mini_;
    if (now.queue && now.index > 0) {
        PlayRequest request;
        request.queue = now.queue;
        request.index = now.index - 1;
        request.video = (*now.queue)[request.index];
        const std::size_t before = back_.size();
        open(std::move(request));
        if (back_.size() > before) {
            back_.pop_back();
        }
        return;
    }
    if (!back_.empty()) {
        PlayRequest request = back_.back();
        back_.pop_back();
        const std::size_t before = back_.size();
        open(std::move(request));
        if (back_.size() > before) {
            back_.pop_back();
        }
    }
}

void Watch::ended() {
    if (sleepAtEnd_) {
        sleepAtEnd_ = false;
        toast("Sleep timer ended");
        controls_->setUpNext(-1);
        noticed_ = true;
        return;
    }
    const auto next = upcoming();
    const bool listed = next && (next->queue || next->waiting);
    if (!next || (!listed && !session_.settings().autoplay)) {
        controls_->setUpNext(-1);
        noticed_ = true;
        return;
    }
    if (background_ || pip_ || listed || mini_) {
        if (ui::Application* app = ui::Application::current()) {
            app->after(0, static_cast<const void*>(this), [this] { playNext(); });
        }
        return;
    }
    noticed_ = true;
    nextAt_ = ui::context().timeMs + kNextMs;
}

void Watch::sleepIn(int minutes) {
    sleepAtEnd_ = false;
    sleepAt_ = minutes > 0 ? ui::context().timeMs + minutes * 60000.0 : 0;
    toast(minutes > 0 ? "Sleep timer: " + std::to_string(minutes) + " min" : "Sleep timer off");
}

void Watch::sleepAtEnd() {
    sleepAt_ = 0;
    sleepAtEnd_ = true;
    toast("Stops at the end of this video");
}

bool Watch::fullscreen() const { return pip_ || !ui::viewport().portrait() || upright_; }

bool Watch::playing() const { return playback_ && playback_->playing() && !background_; }

ui::Rect Watch::pageRect() const {
    const ui::Viewport& view = ui::viewport();
    if (fullscreen()) {
        return {0, 0, view.size.width, view.size.height};
    }
    const float aspect = std::clamp(playback_->aspect(), 0.4f, 2.6f);
    const float h = std::min(view.size.width / aspect, view.size.height * 0.52f);
    return {0, view.safe.top, view.size.width, std::round(h)};
}

float Watch::miniTop() const {
    const ui::Viewport& view = ui::viewport();
    const ui::Application* app = ui::Application::current();
    const float dock = app != nullptr && app->dock() != nullptr && dockWanted() ? dockHeight() : view.safe.bottom;
    return view.size.height - dock - kMiniHeight;
}

ui::Rect Watch::miniRect() const {
    const float h = kMiniHeight - 12;
    const float w = std::min(h * std::clamp(playback_->aspect(), 0.6f, 16.0f / 9), h * 16 / 9);
    return {ui::viewport().safe.left + 6, miniTop() + 4, std::round(w), h - 4};
}

ui::Rect Watch::videoRect() const {
    const float t = mini_ ? 1 : drop_;
    const ui::Rect from = pageRect();
    if (t <= 0) {
        return from;
    }
    const ui::Rect to = miniRect();
    return {mix(from.x, to.x, t), mix(from.y, to.y, t), mix(from.width, to.width, t), mix(from.height, to.height, t)};
}

void Watch::layout(ui::TextMetrics& metrics) {
    const ui::Rect video = pageRect();
    const bool full = fullscreen();
    page_->visible = !full && !mini_;
    page_->hole = video.bottom();
    page_->place({0, 0, frame.width, frame.height}, metrics);
    poster_->place(video, metrics);
    controls_->place(video, metrics);
    const float top = miniTop();
    bar_->frame = {0, top, frame.width, kMiniHeight};
    bar_->setPicture(miniRect());
    bar_->place({0, top, frame.width, kMiniHeight}, metrics);
}

platform::VideoLayer Watch::videoLayer() const {
    platform::VideoLayer layer = playback_->picture();
    const ui::Application* app = ui::Application::current();
    const bool covered = app != nullptr && floatingPicture() && app->hasModal();
    if (audioOnly_ || covered) {
        layer.rgb0 = nullptr;
        layer.width = layer.height = 0;
    }
    const ui::Rect rect = videoRect();
    const ui::Size size = ui::viewport().size;
    layer.placed = true;
    layer.left = rect.x / size.width;
    layer.top = rect.y / size.height;
    layer.width01 = rect.width / size.width;
    layer.height01 = rect.height / size.height;
    layer.above = floatingPicture();
    layer.fit = fill_ && fullscreen() && !floatingPicture() ? platform::VideoFit::Fill : platform::VideoFit::Fit;
    return layer;
}

bool Watch::renderVideo() {
    const bool fresh = playback_->render();
    const double t = ui::context().timeMs;
    const bool poster = !mini_ && drop_ <= 0 && (!playback_->hasPicture() || audioOnly_);
    if (poster_->visible != poster) {
        poster_->visible = poster;
        markDirty();
    }
    const float aspect = playback_->aspect();
    if (aspect != aspect_) {
        aspect_ = aspect;
        markDirty();
        sendPictureShape();
    }
    if (nextAt_ > 0) {
        const double left = nextAt_ - t;
        const bool cancelled = !playback_->ended();
        if (cancelled) {
            nextAt_ = 0;
        } else if (left <= 0) {
            nextAt_ = 0;
            playNext();
            return false;
        } else {
            controls_->setUpNext(static_cast<int>(left / 1000) + 1);
            if (!controls_->upNextShown()) {
                nextAt_ = 0;
            }
        }
    }
    if (sleepAt_ > 0 && t > sleepAt_) {
        sleepAt_ = 0;
        playback_->setPaused(true);
        toast("Sleep timer: paused");
    }
    if (mini_) {
        bar_->progress();
    } else {
        controls_->tick();
    }
    const unsigned downloads = session_.downloads().generation();
    if (downloads != downloads_ && t - downloadsAt_ > 700) {
        downloads_ = downloads;
        downloadsAt_ = t;
        details_->refresh();
    }
    sendPlayback(false);
    if (drop_ != shownDrop_) {
        shownDrop_ = drop_;
        page_->solid = drop_ > 0;
        page_->shiftY = drop_ * miniTop();
        page_->opacity = std::clamp(1 - drop_ * drop_, 0.0f, 1.0f);
        controls_->opacity = drop_ > 0 ? 0.0f : 1.0f;
        bar_->opacity = mini_ ? 1 : std::clamp((drop_ - 0.7f) / 0.3f, 0.0f, 1.0f);
        ui::context().redrawNextFrame = true;
    }
    return fresh;
}

void Watch::applyMode() {
    ui::Application* app = ui::Application::current();
    if (app == nullptr) {
        return;
    }
    const bool moving = drop_ > 0 && !mini_;
    app->setFloatingFront(!mini_);
    app->coverScreens(!mini_ && !moving);
    bar_->visible = mini_ || moving;
    page_->visible = !mini_ && !fullscreen();
    controls_->visible = !mini_;
    shownDrop_ = -1;
    syncBars();
    markDirty();
    app->requestRedraw();
}

void Watch::setMini(bool mini) {
    ui::Application* app = ui::Application::current();
    if (app == nullptr || (mini_ == mini && drop_ == 0)) {
        return;
    }
    app->cancelTimers(this);
    if (mini && !ui::viewport().portrait()) {
        bridge::send("orientation", "portrait");
    }
    upright_ = false;
    controls_->show(false);
    if (!mini) {
        drop_ = mini_ ? 1 : drop_;
        mini_ = false;
    }
    applyMode();
    ui::context().animator->animate(&drop_, mini ? 1.0f : 0.0f, 210, ui::Easing::EaseOutCubic, this);
    app->after(225, static_cast<const void*>(this), [this, mini] {
        mini_ = mini;
        drop_ = 0;
        bar_->refresh();
        applyMode();
        if (mini) {
            leaveShorts();
            reserveChanged();
        }
    });
}

void Watch::dropBy(float delta) {
    if (fullscreen()) {
        gradual_ += delta;
        return;
    }
    if (drop_ <= 0 && delta < 0) {
        gradual_ += delta;
        return;
    }
    const float before = drop_;
    if (ui::context().animator != nullptr) {
        ui::context().animator->cancelTarget(&drop_);
    }
    drop_ = std::clamp(drop_ + delta / std::max(1.0f, miniTop()), 0.0f, 1.0f);
    if (before <= 0 && drop_ > 0) {
        applyMode();
    }
    ui::context().redrawNextFrame = true;
}

void Watch::dropEnd(float velocity) {
    const float moved = gradual_;
    gradual_ = 0;
    if (fullscreen()) {
        if (moved > 90 || velocity > 700) {
            toggleFullscreen();
        } else if (moved < -90 || velocity < -700) {
            openMore();
        }
        return;
    }
    if (drop_ > 0) {
        const bool down = velocity > 500 || (drop_ > 0.28f && velocity > -500);
        const float keep = drop_;
        setMini(down);
        if (!down) {
            drop_ = keep;
            ui::context().animator->animate(&drop_, 0, 180, ui::Easing::EaseOutCubic, this);
        }
        return;
    }
    if (moved < -70 || velocity < -600) {
        toggleFullscreen();
    }
}

void Watch::toggleFullscreen() {
    const bool landscape = !ui::viewport().portrait();
    if (fullscreen()) {
        upright_ = false;
        fill_ = false;
        if (landscape) {
            bridge::send("orientation", "portrait");
        }
    } else if (playback_->aspect() < 1) {
        upright_ = true;
    } else {
        bridge::send("orientation", "landscape");
    }
    controls_->show(true);
    applyMode();
}

void Watch::geometryChanged() {
    if (!ui::viewport().portrait()) {
        upright_ = false;
    } else {
        fill_ = false;
        if (controls_->locked()) {
            controls_->setLocked(false);
            controls_->show(false);
        }
    }
    controls_->refresh();
    applyMode();
}

void Watch::setFill(bool fill) {
    fill_ = fill;
    if (ui::Application* app = ui::Application::current()) {
        app->requestRedraw();
    }
}

void Watch::setBackground(bool background) {
    background_ = background;
    playback_->setPictureNeeded(!audioOnly_ && !background_);
    if (background && nextAt_ > 0) {
        nextAt_ = 0;
        playNext();
    }
}

void Watch::setPictureInPicture(bool on) {
    pip_ = on;
    if (on && mini_) {
        mini_ = false;
        drop_ = 0;
    }
    controls_->setPictureInPicture(on);
    applyMode();
}

void Watch::sendPictureShape() {
    const float shape = std::clamp(playback_->aspect(), 0.42f, 2.38f);
    bridge::send("shape", std::to_string(static_cast<int>(shape * 1000)) + ":1000");
}

void Watch::sendMedia() {
    const std::string line = playback_->title() + "\n" + playback_->channelName() + "\n" + playback_->thumbnail();
    if (line == sentTitle_ || playback_->title().empty()) {
        return;
    }
    sentTitle_ = line;
    bridge::send("media", playback_->title(), playback_->channelName() + "\n" + playback_->thumbnail(),
                 playback_->live() ? 0 : playback_->duration());
}

void Watch::sendPlayback(bool force) {
    const int state = playback_->playing() ? (playback_->buffering() ? 2 : 1) : 0;
    const double t = ui::context().timeMs;
    const double expected = sentPosition_ + (sentState_ == 1 ? (t - sentAt_) / 1000 * playback_->speed() : 0);
    const bool jumped = std::fabs(playback_->position() - expected) > 1.5;
    if (state == sentState_ && !jumped && !force) {
        return;
    }
    if (state == sentState_ && !jumped && t - sentAt_ < 1000) {
        return;
    }
    sentState_ = state;
    sentAt_ = t;
    sentPosition_ = playback_->position();
    bridge::send("playback", state == 1 ? "playing" : state == 2 ? "buffering" : "paused",
                 std::to_string(playback_->speed()) + "\n" + std::to_string(playback_->live() ? 0 : playback_->duration()) +
                     "\n" + (hasNext() ? "1" : "0") + "\n" + (hasPrevious() ? "1" : "0"),
                 playback_->position());
}

void Watch::media(const std::string& command, double number) {
    if (command == "play") {
        if (!playback_->playing()) {
            playback_->setPaused(false);
        }
    } else if (command == "pause") {
        playback_->setPaused(true);
    } else if (command == "toggle") {
        playback_->setPaused(playback_->playing());
    } else if (command == "next") {
        playNext();
    } else if (command == "previous") {
        playPrevious();
    } else if (command == "seek") {
        playback_->seek(number);
    } else if (command == "forward") {
        playback_->seek(playback_->position() + 10);
    } else if (command == "rewind") {
        playback_->seek(playback_->position() - 10);
    }
}

void Watch::openPanel(const std::string& title, std::unique_ptr<ui::View> content) {
    controls_->show(false);
    const ui::Viewport& view = ui::viewport();
    const float part = view.portrait() ? 1 - (pageRect().height + 4) / (view.size.height - view.safe.top) : 0.92f;
    openSheet(title, std::move(content), part, {}, !view.portrait());
}

void Watch::openDescription() {
    openPanel("Description", makeDescriptionPanel(session_, *playback_, [this](double at) { playback_->seek(at); },
                                                  [this] { openTranscript(); }));
}

void Watch::openChapters() {
    if (playback_->live() || !playback_->page() || playback_->page()->chapters.empty()) {
        return;
    }
    openPanel("Chapters", makeChaptersPanel(*playback_, [this](double at) { playback_->seek(at); }, [this] { return playback_->position(); }));
}

void Watch::openComments() {
    if (playback_->live() && playback_->page() && !playback_->page()->liveChat.empty()) {
        openChat();
        return;
    }
    if (!playback_->page()) {
        toast("Still loading");
        return;
    }
    if (playback_->page()->commentsContinuation.empty()) {
        toast("Comments are turned off");
        return;
    }
    openPanel("Comments", makeCommentsPanel(session_, commentsOf(*playback_), [this](double at) { playback_->seek(at); }));
}

void Watch::openChat() {
    if (playback_->page() && !playback_->page()->liveChat.empty()) {
        openPanel("Live chat", makeChatPanel(session_, playback_->page()->liveChat, playback_->id(), playback_->channelId()));
    }
}

void Watch::openTranscript() {
    openPanel("Transcript", makeTranscriptPanel(session_, *playback_, [this](double at) { playback_->seek(at); },
                                                [this] { return playback_->position(); }));
}

void Watch::openMore() {
    std::vector<MenuItem> items;
    items.push_back({"playlist_play", "Up next: " + nextTitle(), [this] { showQueue(); }});
    items.push_back({"description", "Description", [this] { openDescription(); }});
    items.push_back({"file_download", "Download", [this] { playback_->download(); }});
    items.push_back({"share", "Share at " + clockText(playback_->position()),
                     [this] { shareVideo(playback_->request().video, playback_->position()); }});
    items.push_back({"picture_in_picture_alt", "Pop out", [] { bridge::send("pip", {}, {}, 1); }});
    items.push_back({"settings", "Player settings", [this] { openSettings(); }});
    openMenu(playback_->title(), std::move(items));
}

void Watch::openSettings() {
    std::vector<MenuItem> items;
    const youtube::Streams& streams = playback_->streams();
    const std::string now = streams.quality      ? qualityName(*streams.quality)
                            : streams.height > 0 ? qualityName(streams.height)
                                                 : "Auto";
    items.push_back({"tune", "Quality", [this] { chooseQuality(); }, audioOnly_ ? "Audio only" : now});
    items.push_back({"speed", "Playback speed", [this] { chooseSpeed(); }, speedText(playback_->speed())});
    if (!streams.captions.empty()) {
        const int caption = playback_->captionIndex();
        items.push_back({"closed_caption", "Captions", [this] { openCaptions(); },
                         caption < 0 ? "Off" : streams.captions[static_cast<std::size_t>(caption)].name});
    }
    if (streams.audioTracks.size() > 1) {
        std::string name;
        for (const youtube::AudioTrack& track : streams.audioTracks) {
            name = track.id == streams.audioTrack ? track.name : name;
        }
        items.push_back({"language", "Audio track", [this] { chooseAudio(); }, name});
    }
    items.push_back({playback_->loop() ? "repeat_one" : "repeat", "Loop video",
                     [this] {
                         playback_->setLoop(!playback_->loop());
                         toast(playback_->loop() ? "Loop on" : "Loop off");
                     },
                     playback_->loop() ? "On" : "Off"});
    const std::string sleep = sleepAtEnd_    ? "End of video"
                              : sleepAt_ > 0 ? std::to_string(static_cast<int>((sleepAt_ - ui::context().timeMs) / 60000) + 1) + " min left"
                                             : "Off";
    items.push_back({"brightness_2", "Sleep timer", [this] { chooseSleep(); }, sleep});
    items.push_back({"autorenew", "Autoplay",
                     [this] {
                         session_.settings().autoplay = !session_.settings().autoplay;
                         session_.saveSettings();
                         controls_->refresh();
                     },
                     session_.settings().autoplay ? "On" : "Off"});
    if (fullscreen()) {
        items.push_back({"aspect_ratio", "Zoom to fill", [this] { setFill(!fill_); }, fill_ ? "On" : "Off"});
        items.push_back({"lock", "Lock screen", [this] { controls_->setLocked(true); }});
    }
    items.push_back({"equalizer", "Stats for nerds", [this] {
                         controls_->setStats(!controls_->statsShown());
                         controls_->markDirty();
                     }, controls_->statsShown() ? "On" : "Off"});
    items.push_back({"open_in_new", "Open in browser", [this] { openInBrowser("https://www.youtube.com/watch?v=" + playback_->id()); }});
    openMenu("", std::move(items));
}

void Watch::chooseQuality() {
    std::vector<MenuItem> items;
    const auto& picked = playback_->streams().quality;
    for (const youtube::Quality& quality : qualityMenu(playback_->streams())) {
        const bool current = !audioOnly_ && picked && picked->height == quality.height && picked->fps == quality.fps;
        items.push_back({"", qualityName(quality), [this, quality] {
                             audioOnly_ = false;
                             playback_->setPictureNeeded(true);
                             playback_->setQuality(quality);
                         }, "", current});
    }
    if (items.empty()) {
        for (const int height : {1080, 720, 480, 360, 240, 144}) {
            items.push_back({"", qualityName(height), [this, height] {
                                 audioOnly_ = false;
                                 playback_->setPictureNeeded(true);
                                 playback_->setHeight(height);
                             }, "", !audioOnly_ && playback_->height() == height});
        }
    }
    items.push_back({"", "Audio only", [this] {
                         audioOnly_ = true;
                         playback_->setPictureNeeded(false);
                         controls_->refresh();
                         markDirty();
                     }, "", audioOnly_});
    openMenu("Quality for this video", std::move(items));
}

void Watch::chooseSpeed() {
    std::vector<MenuItem> items;
    for (const double speed : speeds()) {
        items.push_back({"", speed == 1 ? "Normal" : speedText(speed), [this, speed] {
                             playback_->setSpeed(speed);
                             controls_->refresh();
                             sendPlayback(true);
                         }, "", std::fabs(speed - playback_->speed()) < 0.01});
    }
    openMenu("Playback speed", std::move(items));
}

void Watch::openCaptions() {
    std::vector<MenuItem> items;
    const int current = playback_->captionIndex();
    items.push_back({"", "Off", [this] { playback_->setCaption({}); }, "", current < 0});
    const auto& captions = playback_->streams().captions;
    const std::string mine = (session_.settings().language.empty() ? bridge::ask("language") : session_.settings().language).substr(0, 2);
    std::vector<std::size_t> order;
    for (const bool first : {true, false}) {
        for (std::size_t i = 0; i < captions.size(); ++i) {
            if ((captions[i].language.compare(0, 2, mine) == 0) == first) {
                order.push_back(i);
            }
        }
    }
    for (const std::size_t i : order) {
        items.push_back({"", captions[i].name.empty() ? captions[i].language : captions[i].name,
                         [this, language = captions[i].language] { playback_->setCaption(language); }, "",
                         static_cast<int>(i) == current});
    }
    openMenu("Captions", std::move(items));
}

void Watch::chooseAudio() {
    std::vector<MenuItem> items;
    for (const youtube::AudioTrack& track : playback_->streams().audioTracks) {
        items.push_back({"", track.name.empty() ? track.id : track.name, [this, id = track.id] { playback_->setAudioTrack(id); },
                         "", track.id == playback_->streams().audioTrack});
    }
    openMenu("Audio track", std::move(items));
}

void Watch::chooseSleep() {
    std::vector<MenuItem> items;
    items.push_back({"", "Off", [this] { sleepIn(0); }, "", sleepAt_ <= 0 && !sleepAtEnd_});
    for (const int minutes : {10, 15, 20, 30, 45, 60, 90}) {
        items.push_back({"", std::to_string(minutes) + " minutes", [this, minutes] { sleepIn(minutes); }});
    }
    items.push_back({"", "End of video", [this] { sleepAtEnd(); }, "", sleepAtEnd_});
    openMenu("Sleep timer", std::move(items));
}

void Watch::showQueue() {
    auto list = std::make_unique<Feed>(*this, Feed::Look::Rows);
    list->reserve = false;
    list->canRefresh = false;
    list->playingId = playback_->id();
    youtube::VideoPage page;
    const PlayRequest& request = playback_->request();
    const std::size_t waiting = session_.watchQueue().size();
    for (const youtube::Video& video : session_.watchQueue()) {
        page.items.push_back(video);
    }
    if (request.queue) {
        for (const youtube::Video& video : *request.queue) {
            page.items.push_back(video);
        }
    } else if (playback_->page()) {
        for (const youtube::Video& video : playback_->page()->related) {
            if (!video.playlist && !video.isChannel && !video.isShort) {
                page.items.push_back(video);
            }
        }
    }
    auto header = std::make_unique<HScroll>();
    header->margin.bottom = 12;
    auto* loop = header->row()->add<Chip>("Loop", std::function<void()>{}, "repeat");
    loop->setSelected(session_.repeat == RepeatMode::Endless);
    loop->onPress = [this, loop] {
        session_.repeat = session_.repeat == RepeatMode::Endless ? RepeatMode::Off : RepeatMode::Endless;
        loop->setSelected(session_.repeat == RepeatMode::Endless);
    };
    if (request.queue) {
        header->row()->add<Chip>("Shuffle", [this] {
            const PlayRequest& now = playback_->request();
            auto mixed = std::make_shared<std::vector<youtube::Video>>();
            std::vector<youtube::Video> rest;
            for (std::size_t i = 0; i < now.queue->size(); ++i) {
                if (i != now.index) {
                    rest.push_back((*now.queue)[i]);
                }
            }
            mixed->push_back((*now.queue)[now.index]);
            shuffle(rest);
            mixed->insert(mixed->end(), rest.begin(), rest.end());
            playback_->setQueue(mixed, 0);
            closeSheet();
            details_->refresh();
            toast("Shuffled");
        }, "shuffle");
    }
    if (waiting > 0) {
        header->row()->add<Chip>("Clear queue", [this] {
            session_.watchQueue().clear();
            closeSheet();
            details_->refresh();
        }, "close");
    }
    list->addHeader(std::move(header));
    list->shelf = false;
    list->show(std::move(page));
    list->menuExtras = [this](std::vector<MenuItem>& items, const youtube::Video& video) {
        auto& queue = session_.watchQueue();
        for (std::size_t i = 0; i < queue.size(); ++i) {
            if (queue[i].id == video.id) {
                items.push_back({"delete", "Remove from queue", [this, id = video.id] {
                                     auto& now = session_.watchQueue();
                                     now.erase(std::remove_if(now.begin(), now.end(), [&](const youtube::Video& v) { return v.id == id; }), now.end());
                                     closeSheet();
                                     details_->refresh();
                                 }});
            }
        }
    };
    const Queue queue = request.queue;
    list->onOpen = [this, queue](const youtube::Video& video, std::size_t) {
        closeSheet();
        PlayRequest next;
        next.video = video;
        auto& waitingNow = session_.watchQueue();
        for (auto it = waitingNow.begin(); it != waitingNow.end(); ++it) {
            if (it->id == video.id) {
                waitingNow.erase(it);
                break;
            }
        }
        if (queue) {
            for (std::size_t i = 0; i < queue->size(); ++i) {
                if ((*queue)[i].id == video.id) {
                    next.queue = queue;
                    next.index = i;
                }
            }
        }
        open(std::move(next));
    };
    openPanel(request.queue ? "Playlist" : "Up next", std::move(list));
}

void play(AppSession& session, const youtube::Video& video, Queue queue, std::size_t index) {
    ui::Application* app = ui::Application::current();
    if (app == nullptr || video.id.empty()) {
        return;
    }
    PlayRequest request;
    request.video = video;
    request.queue = std::move(queue);
    request.index = index;
    stopShorts();
    if (Watch* watch = Watch::current()) {
        watch->open(std::move(request));
        return;
    }
    app->setFloating(std::make_unique<Watch>(session, std::move(request)));
}

void playId(AppSession& session, const std::string& videoId, double at) {
    ui::Application* app = ui::Application::current();
    if (app == nullptr || videoId.empty()) {
        return;
    }
    PlayRequest request;
    request.video.id = videoId;
    request.video.thumbnail = "https://i.ytimg.com/vi/" + videoId + "/hqdefault.jpg";
    request.at = at;
    stopShorts();
    if (Watch* watch = Watch::current()) {
        watch->open(std::move(request));
        return;
    }
    app->setFloating(std::make_unique<Watch>(session, std::move(request)));
}

bool playerOpen() { return Watch::current() != nullptr; }

void closePlayer() {
    ui::Application* app = ui::Application::current();
    if (app == nullptr || Watch::current() == nullptr) {
        return;
    }
    app->setFloating(nullptr);
    reserveChanged();
    syncBars();
    resumeShorts();
}

void minimizePlayer() {
    if (Watch* watch = Watch::current(); watch != nullptr && !watch->mini()) {
        watch->setMini(true);
    }
}

}  // namespace playtube::app::phone
