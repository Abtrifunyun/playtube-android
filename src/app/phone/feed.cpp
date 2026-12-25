#include "app/phone/feed.hpp"

#include <nanovg.h>

#include <algorithm>
#include <set>

#include "app/phone/phone.hpp"
#include "app/phone/sections.hpp"
#include "app/shell/chrome.hpp"
#include "core/log.hpp"
#include "ui/context.hpp"
#include "ui/draw.hpp"
#include "ui/list.hpp"
#include "ui/widgets.hpp"

namespace playtube::app::phone {

namespace {

constexpr float kShortWidth = 236;
constexpr float kShortHeight = 420;

class ShortsSource : public ui::DataSource {
public:
    ShortsSource(AppSession& session, std::vector<youtube::Video> shorts)
        : session_(session), shorts_(std::make_shared<const std::vector<youtube::Video>>(std::move(shorts))) {}
    int count() const override { return static_cast<int>(shorts_->size()); }
    std::unique_ptr<ui::View> create() override { return std::make_unique<ShortCard>(); }
    void bind(ui::View& view, int index) override {
        auto& card = static_cast<ShortCard&>(view);
        const youtube::Video& video = (*shorts_)[static_cast<std::size_t>(index)];
        card.show(video);
        AppSession* session = &session_;
        card.onPress = [session, shorts = shorts_, index] {
            openShortsAt(*session, shorts, static_cast<std::size_t>(index));
        };
        card.onMenu = [session, video] { videoMenu(*session, video); };
    }

private:
    AppSession& session_;
    Queue shorts_;
};

}  // namespace

class Feed::Shelf : public ui::Box {
public:
    explicit Shelf(AppSession& session) : ui::Box(ui::Axis::Column), session_(session) {
        padding = {10, 0, 0, 0};
        gap = 14;
        auto* head = add<ui::Box>(ui::Axis::Row);
        head->padding = {0, kSide, 0, kSide};
        head->gap = 12;
        head->crossAlign = ui::CrossAlign::Center;
        head->add<IconPicture>("shorts", 40.0f, ui::Color{0xFF, 0x20, 0x40, 0xFF});
        head->add<ui::Label>("Shorts", text(30, ui::FontWeight::Bold));
        list_ = add<ui::HList>(ui::Size{kShortWidth, kShortHeight}, 14.0f);
        list_->padding = {0, kSide, 0, kSide};
    }
    void show(const std::vector<youtube::Video>& listed) {
        if (!listed.empty() && !key_.empty() && key_ == listed.front().id + std::to_string(listed.size())) {
            return;
        }
        key_ = listed.empty() ? std::string() : listed.front().id + std::to_string(listed.size());
        list_->setSource(std::make_unique<ShortsSource>(session_, listed));
    }
    static float tall() { return 10 + 44 + 14 + kShortHeight + 34; }

private:
    AppSession& session_;
    ui::HList* list_;
    std::string key_;
};

class Feed::State : public ui::Box {
public:
    State() : ui::Box(ui::Axis::Column) {
        crossAlign = ui::CrossAlign::Center;
        padding = {60, 50, 40, 50};
        gap = 26;
        spinner_ = add<ui::Spinner>();
        label_ = add<ui::Label>("", text(25));
        label_->maxLines = 5;
        label_->align = ui::TextAlign::Center;
        label_->width = ui::SizeSpec::fill();
        label_->color = ui::theme().textSecondary;
        retry_ = add<Chip>("Try again", [this] {
            if (onRetry) {
                const auto run = onRetry;
                run();
            }
        });
    }
    void show(bool busy, const std::string& message, bool retry) {
        spinner_->visible = busy;
        label_->setText(message);
        label_->visible = !message.empty();
        retry_->visible = retry;
        markDirty();
    }
    std::function<void()> onRetry;

private:
    ui::Spinner* spinner_;
    ui::Label* label_;
    Chip* retry_;
};

Feed::Feed(ShellScreen& owner, Look look) : owner_(owner), look_(look) {
    setSource(this);
    reserve = true;
    onNearEnd = [this] { fetchMore(); };
}

ui::View* Feed::addHeader(std::unique_ptr<ui::View> header) {
    ui::View* raw = header.get();
    headers_.push_back({raw, std::move(header)});
    rebuild();
    return raw;
}

void Feed::load(First first, More more, bool keepOld) {
    first_ = std::move(first);
    more_ = std::move(more);
    fetchFirst(keepOld);
}

void Feed::fetchFirst(bool keepOld) {
    const unsigned generation = ++generation_;
    loading_ = true;
    loadingMore_ = false;
    error_.clear();
    text_.clear();
    if (!keepOld) {
        videos_.clear();
        pageStarts_.clear();
        token_.clear();
        loadedOnce_ = false;
    }
    onRefresh = canRefresh ? std::function<void()>([this] { fetchFirst(true); }) : nullptr;
    rebuild();
    const First first = first_;
    const core::CancelToken cancel = owner_.cancelToken();
    owner_.run<Result>([first, cancel] { return first(cancel); },
                       [this, generation](Result page) {
                           if (generation != generation_) {
                               return;
                           }
                           loading_ = false;
                           setRefreshing(false);
                           if (!page.ok()) {
                               PF_LOG_WARN("feed: %s", page.error().message.c_str());
                               if (videos_.empty()) {
                                   error_ = errorText(page.error());
                               } else {
                                   toast(errorText(page.error()));
                               }
                               rebuild();
                               return;
                           }
                           videos_.clear();
                           pageStarts_.clear();
                           loadedOnce_ = true;
                           append(page.value());
                           rebuild();
                           if (onPage) {
                               const auto run = onPage;
                               run(page.value());
                           }
                       });
}

void Feed::show(youtube::VideoPage page, More more) {
    ++generation_;
    more_ = std::move(more);
    loading_ = false;
    loadingMore_ = false;
    loadedOnce_ = true;
    error_.clear();
    text_.clear();
    videos_.clear();
    pageStarts_.clear();
    append(page);
    rebuild();
}

void Feed::clear() {
    ++generation_;
    loading_ = false;
    loadingMore_ = false;
    loadedOnce_ = false;
    videos_.clear();
    pageStarts_.clear();
    token_.clear();
    error_.clear();
    text_.clear();
    rebuild();
}

void Feed::message(const std::string& words) {
    clear();
    text_ = words;
    rebuild();
}

void Feed::filter(std::function<bool(const youtube::Video&)> keep) {
    keep_ = std::move(keep);
    rebuild();
    toTop();
}

void Feed::remove(const std::string& videoId) {
    for (std::size_t i = 0; i < videos_.size(); ++i) {
        if (videos_[i].id == videoId) {
            videos_.erase(videos_.begin() + static_cast<std::ptrdiff_t>(i));
            for (std::size_t& start : pageStarts_) {
                if (start > i) {
                    --start;
                }
            }
            break;
        }
    }
    rebuild();
}

void Feed::append(const youtube::VideoPage& page) {
    std::set<std::string> known;
    for (const youtube::Video& video : videos_) {
        known.insert(video.id);
    }
    pageStarts_.push_back(videos_.size());
    for (const youtube::Video& video : page.items) {
        if (video.id.empty() || known.insert(video.id).second) {
            videos_.push_back(video);
        }
    }
    token_ = page.continuation;
}

void Feed::rebuild() {
    items_.clear();
    for (std::size_t i = 0; i < headers_.size(); ++i) {
        items_.push_back({kHeaderBase + static_cast<int>(i), i, {}});
    }
    const bool showShorts = shorts && owner_.session().settings().shorts;
    for (std::size_t p = 0; p < pageStarts_.size(); ++p) {
        const std::size_t end = p + 1 < pageStarts_.size() ? pageStarts_[p + 1] : videos_.size();
        std::vector<youtube::Video> short_;
        std::vector<Item> cards;
        for (std::size_t i = pageStarts_[p]; i < end; ++i) {
            const youtube::Video& video = videos_[i];
            if (keep_ && !keep_(video)) {
                continue;
            }
            if (video.isShort && !showShorts) {
                continue;
            }
            if (video.isShort && shelf) {
                short_.push_back(video);
                continue;
            }
            cards.push_back({video.isChannel ? kChannel : look_ == Look::Rows ? kRow : kCard, i, {}});
        }
        const std::size_t before = std::min<std::size_t>(cards.size(), 3);
        for (std::size_t i = 0; i < cards.size(); ++i) {
            if (i == before && short_.size() > 1) {
                items_.push_back({kShelf, 0, short_});
            }
            items_.push_back(cards[i]);
        }
        if (cards.size() <= before && short_.size() > 1) {
            items_.push_back({kShelf, 0, short_});
        }
    }
    const bool nothing = items_.size() == headers_.size();
    if (loading_ ? nothing : (nothing || !token_.empty() || !error_.empty())) {
        if (!(nothing && !loading_ && !loadedOnce_ && error_.empty() && text_.empty())) {
            items_.push_back({kState, nothing ? 1u : 0u, {}});
        }
    }
    reload();
}

int Feed::count() { return static_cast<int>(items_.size()); }

int Feed::kind(int index) { return items_[static_cast<std::size_t>(index)].kind; }

bool Feed::wide(int index) {
    const int kind = items_[static_cast<std::size_t>(index)].kind;
    return kind != kCard && kind != kRow && kind != kChannel;
}

float Feed::height(int index, float width, ui::TextMetrics& metrics) {
    const Item& item = items_[static_cast<std::size_t>(index)];
    switch (item.kind) {
    case kCard:
        return BigCard::heightFor(width);
    case kRow:
        return SmallCard::kHeight;
    case kChannel:
        return ChannelCard::kHeight;
    case kShelf:
        return Shelf::tall();
    case kState:
        return item.index == 1 ? 420.0f : 150.0f;
    default:
        break;
    }
    ui::View* view = headers_[item.index].view;
    return view->visible ? ui::resolveSize(*view, {width, 1.0e6f}, metrics).height + view->margin.vertical() : 0;
}

std::unique_ptr<ui::View> Feed::create(int kind) {
    AppSession& session = owner_.session();
    switch (kind) {
    case kCard:
        return std::make_unique<BigCard>(session);
    case kRow:
        return std::make_unique<SmallCard>(session);
    case kChannel:
        return std::make_unique<ChannelCard>();
    case kShelf:
        return std::make_unique<Shelf>(session);
    case kState:
        return std::make_unique<State>();
    default:
        return std::move(headers_[static_cast<std::size_t>(kind - kHeaderBase)].parked);
    }
}

void Feed::bind(ui::View& view, int index) {
    const Item& item = items_[static_cast<std::size_t>(index)];
    if (item.kind == kShelf) {
        static_cast<Shelf&>(view).show(item.shorts);
        return;
    }
    if (item.kind == kState) {
        auto& state = static_cast<State&>(view);
        const bool failed = !error_.empty();
        const bool empty = item.index == 1 && !loading_ && !failed;
        state.show(loading_ || (!failed && !empty), failed ? error_ : empty ? (text_.empty() ? emptyText : text_) : "",
                   failed);
        state.onRetry = [this] {
            if (first_) {
                fetchFirst(false);
            }
        };
        return;
    }
    if (item.kind >= kHeaderBase) {
        return;
    }
    const youtube::Video video = videos_[item.index];
    const std::size_t at = item.index;
    if (item.kind == kChannel) {
        auto& card = static_cast<ChannelCard&>(view);
        card.show(video);
        card.onPress = [this, video, at] { open(video, at); };
        return;
    }
    if (item.kind == kRow) {
        auto& card = static_cast<SmallCard&>(view);
        card.show(video);
        if (note) {
            const std::string line = note(video);
            if (!line.empty()) {
                card.setNote(line);
            }
        }
        card.setPlaying(!playingId.empty() && playingId == video.id);
        card.onPress = [this, video, at] { open(video, at); };
        card.onMenu = [this, video] { menu(video); };
        return;
    }
    auto& card = static_cast<BigCard&>(view);
    card.show(video);
    card.onPress = [this, video, at] { open(video, at); };
    card.onMenu = [this, video] { menu(video); };
    AppSession* session = &owner_.session();
    card.onChannel = [session, video] {
        if (!video.channelId.empty()) {
            openChannelPage(*session, video.channelId, video.channelName);
        } else if (!video.playlist) {
            phone::background<core::Result<youtube::NextReply>>(
                [session, id = video.id] { return session->youtube().next(id); },
                [session](core::Result<youtube::NextReply> next) {
                    if (next.ok() && !next.value().owner.id.empty()) {
                        openChannelPage(*session, next.value().owner.id, next.value().owner.name);
                    }
                });
        }
    };
}

void Feed::open(const youtube::Video& video, std::size_t index) {
    AppSession& session = owner_.session();
    if (video.isChannel || video.mix) {
        openItem(session, video);
        return;
    }
    if (video.playlist) {
        openPlaylistPage(session, video);
        return;
    }
    if (onOpen) {
        const auto run = onOpen;
        run(video, index);
        return;
    }
    if (video.isShort) {
        auto one = std::make_shared<std::vector<youtube::Video>>();
        std::size_t place = 0;
        for (const youtube::Video& other : videos_) {
            if (other.isShort) {
                if (other.id == video.id) {
                    place = one->size();
                }
                one->push_back(other);
            }
        }
        openShortsAt(session, one, place);
        return;
    }
    play(session, video);
}

void Feed::menu(const youtube::Video& video) {
    std::vector<MenuItem> extras;
    if (menuExtras) {
        menuExtras(extras, video);
    }
    videoMenu(owner_.session(), video, {}, std::move(extras));
}

void Feed::fetchMore() {
    if (loading_ || loadingMore_ || token_.empty() || !more_) {
        return;
    }
    loadingMore_ = true;
    const unsigned generation = generation_;
    const std::string token = token_;
    const More more = more_;
    const core::CancelToken cancel = owner_.cancelToken();
    owner_.run<Result>([more, token, cancel] { return more(token, cancel); },
                       [this, generation](Result page) {
                           if (generation != generation_) {
                               return;
                           }
                           loadingMore_ = false;
                           if (!page.ok()) {
                               PF_LOG_WARN("feed: next page: %s", page.error().message.c_str());
                               token_.clear();
                               rebuild();
                               return;
                           }
                           append(page.value());
                           rebuild();
                           if (onPage) {
                               const auto run = onPage;
                               run(page.value());
                           }
                       });
}

}  // namespace playtube::app::phone
