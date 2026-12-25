#include "app/phone/cards.hpp"

#include <nanovg.h>

#include <algorithm>
#include <cmath>

#include "app/phone/phone.hpp"
#include "app/shell/cards.hpp"
#include "core/utf.hpp"
#include "ui/draw.hpp"
#include "ui/sprites.hpp"

namespace playtube::app::phone {

namespace {

constexpr float kTextArea = 158;

const ui::Color kRed{0xFF, 0x00, 0x33, 0xFF};

}  // namespace

std::string cardMeta(const youtube::Video& video) {
    std::string out = core::withoutEmoji(video.channelName);
    const auto add = [&out](const std::string& part) {
        if (!part.empty()) {
            out += (out.empty() ? "" : " \xC2\xB7 ") + part;
        }
    };
    add(video.viewsText);
    add(video.publishedText);
    return out;
}

class Thumb::Watched : public ui::View {
public:
    Watched() {
        width = ui::SizeSpec::fill();
        height = ui::SizeSpec::fixed(6);
        visible = false;
    }
    int percent = 0;
    void draw(NVGcontext* vg) const override {
        nvgBeginPath(vg);
        nvgRect(vg, 0, 0, frame.width, frame.height);
        nvgFillColor(vg, nvgRGBA(0xFF, 0xFF, 0xFF, 0x60));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgRect(vg, 0, 0, frame.width * static_cast<float>(percent) / 100, frame.height);
        nvgFillColor(vg, ui::nvgColor(kRed));
        nvgFill(vg);
    }
};

Thumb::Thumb(float radius) {
    horizontal = ui::CrossAlign::End;
    vertical = ui::CrossAlign::End;
    clip = true;
    image_ = add<ui::ImageView>();
    image_->width = ui::SizeSpec::fill();
    image_->height = ui::SizeSpec::fill();
    image_->cornerRadius = radius;
    watched_ = add<Watched>();
    badge_ = add<ui::Label>("", text(20, ui::FontWeight::SemiBold));
    badge_->padding = {3, 9, 3, 9};
    badge_->margin = {0, 12, 14, 0};
    badge_->cornerRadius = 7;
    badge_->color = ui::Color{255, 255, 255, 255};
}

void Thumb::show(AppSession& session, const youtube::Video& video, bool large) {
    if (large && !video.playlist && !video.isChannel && !video.id.empty() && !video.isShort) {
        image_->setUrl("https://i.ytimg.com/vi/" + video.id + "/hq720.jpg", video.thumbnail);
    } else {
        image_->setUrl(video.thumbnail);
    }
    std::string badge = video.durationText;
    ui::Color plate{0, 0, 0, 0xC0};
    if (video.playlist) {
        badge = video.videoCountText.empty() ? "Playlist" : video.videoCountText;
    } else if (video.live) {
        badge = "LIVE";
        plate = kRed;
    }
    badge_->setText(badge);
    badge_->background = plate;
    badge_->visible = !badge.empty();
    int percent = video.live || video.playlist ? -1 : video.percentWatched;
    if (!video.id.empty() && !video.playlist && !video.live) {
        percent = std::max(percent, session.progress().percent(video.id));
    }
    watched_->percent = std::clamp(percent, 0, 100);
    watched_->visible = percent > 0;
    markDirty();
}

BigCard::BigCard(AppSession& session) : Tap({}, ui::Axis::Column), session_(session) {
    crossAlign = ui::CrossAlign::Start;
    thumb_ = add<Thumb>(0.0f);
    thumb_->width = ui::SizeSpec::fill();
    row_ = add<ui::Box>(ui::Axis::Row);
    row_->width = ui::SizeSpec::fill();
    row_->padding = {16, 6, 0, kSide};
    row_->gap = 18;
    avatar_ = row_->add<Avatar>(66.0f);
    avatar_->onPress = [this] {
        if (onChannel) {
            const auto run = onChannel;
            run();
        }
    };
    auto* texts = row_->add<ui::Box>(ui::Axis::Column);
    texts->width = ui::SizeSpec::fill();
    texts->gap = 5;
    title_ = texts->add<ui::Label>("", text(26, ui::FontWeight::SemiBold));
    title_->maxLines = 2;
    title_->width = ui::SizeSpec::fill();
    meta_ = texts->add<ui::Label>("", text(kMetaSize));
    meta_->maxLines = 2;
    meta_->width = ui::SizeSpec::fill();
    meta_->color = ui::theme().textSecondary;
    auto* menu = row_->add<IconTap>("more_vert", [this] {
        if (onMenu) {
            const auto run = onMenu;
            run();
        }
    }, 36.0f, 60.0f);
    menu->margin.top = -8;
    onHold = [this] {
        if (onMenu) {
            const auto run = onMenu;
            run();
        }
    };
}

BigCard::~BigCard() { *generation_ = -1; }

float BigCard::heightFor(float width) {
    return static_cast<float>(std::round(static_cast<double>(width) * 9 / 16)) + kTextArea;
}

void BigCard::layout(ui::TextMetrics& metrics) {
    const bool several = frame.width < ui::viewport().size.width - 60;
    const float side = several ? 9 : 0;
    padding = {several ? 9.0f : 0.0f, side, 0, side};
    thumb_->image()->cornerRadius = several ? 16 : 0;
    row_->padding.left = several ? 4 : kSide;
    thumb_->height = ui::SizeSpec::fixed(
        static_cast<float>(std::round(static_cast<double>(frame.width - 2 * side) * 9 / 16)));
    ui::Box::layout(metrics);
}

void BigCard::show(const youtube::Video& video) {
    thumb_->show(session_, video, true);
    title_->setText(core::withoutEmoji(video.title));
    meta_->setText(cardMeta(video));
    avatar_->show(video.channelName, video.channelAvatar);
    const int generation = ++*generation_;
    if (session_.settings().dearrow && !video.playlist && !video.isChannel && !video.id.empty()) {
        std::weak_ptr<int> alive = generation_;
        const std::string original = video.thumbnail;
        session_.branding(video.id, [this, alive, generation, original](const AppSession::Branding& branding) {
            const auto now = alive.lock();
            if (!now || *now != generation) {
                return;
            }
            if (!branding.title.empty()) {
                title_->setText(core::withoutEmoji(branding.title));
            }
            if (!branding.thumbnail.empty()) {
                thumb_->image()->setUrl(branding.thumbnail, original);
            }
        });
    }
}

SmallCard::SmallCard(AppSession& session) : session_(session) {
    crossAlign = ui::CrossAlign::Start;
    padding = {8, 4, 8, kSide};
    gap = 20;
    thumb_ = add<Thumb>(14.0f);
    thumb_->width = ui::SizeSpec::fixed(272);
    thumb_->height = ui::SizeSpec::fixed(153);
    auto* texts = add<ui::Box>(ui::Axis::Column);
    texts->width = ui::SizeSpec::fill();
    texts->gap = 4;
    title_ = texts->add<ui::Label>("", text(24, ui::FontWeight::SemiBold));
    title_->maxLines = 2;
    title_->width = ui::SizeSpec::fill();
    channel_ = texts->add<ui::Label>("", text(20));
    channel_->width = ui::SizeSpec::fill();
    channel_->color = ui::theme().textSecondary;
    meta_ = texts->add<ui::Label>("", text(20));
    meta_->width = ui::SizeSpec::fill();
    meta_->color = ui::theme().textSecondary;
    menu_ = add<IconTap>("more_vert", [this] {
        if (onMenu) {
            const auto run = onMenu;
            run();
        }
    }, 34.0f, 56.0f);
    onHold = [this] {
        if (onMenu) {
            const auto run = onMenu;
            run();
        }
    };
}

void SmallCard::show(const youtube::Video& video) {
    thumb_->show(session_, video, false);
    title_->setText(core::withoutEmoji(video.title));
    channel_->setText(core::withoutEmoji(video.channelName));
    channel_->visible = !video.channelName.empty();
    const std::string meta = videoMeta(video);
    meta_->setText(meta);
    meta_->visible = !meta.empty();
    background = ui::Color{0, 0, 0, 0};
    markDirty();
}

void SmallCard::setNote(const std::string& note) {
    meta_->setText(note);
    meta_->visible = !note.empty();
    markDirty();
}

void SmallCard::setPlaying(bool playing) {
    background = playing ? faint() : ui::Color{0, 0, 0, 0};
    markDirty();
}

class ShortCard::Shade : public ui::View {
public:
    void draw(NVGcontext* vg) const override {
        const int across = static_cast<int>(frame.width);
        const int tall = static_cast<int>(frame.height * 0.45f);
        ui::drawVerticalFade(vg, 0, frame.height - static_cast<float>(tall), across, tall, tall,
                             ui::Color{0, 0, 0, 255}, 0, 0xC8);
    }
};

ShortCard::ShortCard() : Tap({}, ui::Axis::Column) {
    crossAlign = ui::CrossAlign::Start;
    cornerRadius = 18;
    clip = true;
    image_ = add<ui::ImageView>();
    image_->cornerRadius = 18;
    image_->width = ui::SizeSpec::fixed(0);
    image_->height = ui::SizeSpec::fixed(0);
    shade_ = add<Shade>();
    shade_->width = ui::SizeSpec::fixed(0);
    shade_->height = ui::SizeSpec::fixed(0);
    auto* spacer = add<ui::View>();
    spacer->height = ui::SizeSpec::fill();
    title_ = add<ui::Label>("", text(23, ui::FontWeight::SemiBold));
    title_->maxLines = 2;
    title_->width = ui::SizeSpec::fill();
    title_->color = ui::Color{255, 255, 255, 255};
    views_ = add<ui::Label>("", text(20));
    views_->width = ui::SizeSpec::fill();
    views_->padding = {0, 14, 14, 14};
    views_->color = ui::Color{255, 255, 255, 0xD0};
    onHold = [this] {
        if (onMenu) {
            const auto run = onMenu;
            run();
        }
    };
}

void ShortCard::layout(ui::TextMetrics& metrics) {
    ui::Box::layout(metrics);
    image_->place({0, 0, frame.width, frame.height}, metrics);
    shade_->place({0, 0, frame.width, frame.height}, metrics);
}

void ShortCard::show(const youtube::Video& video) {
    image_->setUrl("https://i.ytimg.com/vi/" + video.id + "/oardefault.jpg", video.thumbnail);
    title_->setText(core::withoutEmoji(video.title));
    views_->setText(video.viewsText);
    views_->visible = !video.viewsText.empty();
    title_->padding = {0, 14, video.viewsText.empty() ? 14.0f : 2.0f, 14};
    markDirty();
}

MiniCard::MiniCard(AppSession& session, const youtube::Video& video) : Tap({}, ui::Axis::Column) {
    width = ui::SizeSpec::fixed(272);
    crossAlign = ui::CrossAlign::Start;
    gap = 8;
    auto* thumb = add<Thumb>(14.0f);
    thumb->width = ui::SizeSpec::fill();
    thumb->height = ui::SizeSpec::fixed(153);
    thumb->show(session, video, false);
    auto* title = add<ui::Label>(core::withoutEmoji(video.title), text(22, ui::FontWeight::SemiBold));
    title->maxLines = 2;
    title->width = ui::SizeSpec::fill();
    const std::string under = video.isChannel ? video.viewsText : video.channelName;
    auto* channel = add<ui::Label>(core::withoutEmoji(under), text(19));
    channel->width = ui::SizeSpec::fill();
    channel->color = ui::theme().textSecondary;
    AppSession* shared = &session;
    onPress = [shared, video] {
        if (video.playlist) {
            openPlaylistPage(*shared, video);
        } else if (video.isChannel) {
            openChannelPage(*shared, video.id, video.title);
        } else {
            play(*shared, video);
        }
    };
    onHold = [shared, video] { videoMenu(*shared, video); };
}

ChannelCard::ChannelCard() {
    padding = {12, kSide, 12, kSide};
    gap = 30;
    avatar_ = add<Avatar>(130.0f);
    avatar_->margin = {0, 40, 0, 60};
    auto* texts = add<ui::Box>(ui::Axis::Column);
    texts->width = ui::SizeSpec::fill();
    texts->gap = 6;
    name_ = texts->add<ui::Label>("", text(28, ui::FontWeight::SemiBold));
    name_->width = ui::SizeSpec::fill();
    meta_ = texts->add<ui::Label>("", text(kMetaSize));
    meta_->maxLines = 2;
    meta_->width = ui::SizeSpec::fill();
    meta_->color = ui::theme().textSecondary;
}

void ChannelCard::show(const youtube::Video& channel) {
    avatar_->show(channel.title.empty() ? channel.channelName : channel.title, channel.thumbnail);
    name_->setText(core::withoutEmoji(channel.title.empty() ? channel.channelName : channel.title));
    std::string meta = channel.channelName != channel.title ? channel.channelName : std::string();
    const std::string counts = videoMeta(channel);
    if (!counts.empty()) {
        meta += (meta.empty() ? "" : " \xC2\xB7 ") + counts;
    }
    meta_->setText(meta);
    markDirty();
}

}  // namespace playtube::app::phone
