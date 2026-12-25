#include "app/phone/main_screen.hpp"

#include <nanovg.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <thread>
#include <utility>

#include "app/phone/playback.hpp"
#include "app/shell/cards.hpp"
#include "app/shell/chrome.hpp"
#include "app/shell/local_feed.hpp"
#include "app/shell/video_pages.hpp"
#include "core/log.hpp"
#include "core/utf.hpp"
#include "platform/platform.hpp"
#include "ui/draw.hpp"
#include "youtube/feed.hpp"
#include "youtube/parse.hpp"
#include "youtube/search_filters.hpp"

namespace playtube::app::phone {

namespace {

MainScreen* gMain = nullptr;
Dock* gDock = nullptr;

using Result = core::Result<youtube::VideoPage>;

struct Mix {
    std::mutex mutex;
    std::vector<std::pair<std::string, std::string>> topics;
    std::size_t next = 0;
};

Result mixed(AppSession& session, const std::shared_ptr<Mix>& mix, const core::CancelToken& cancel) {
    std::vector<std::pair<std::string, std::string>> round;
    {
        std::lock_guard<std::mutex> lock(mix->mutex);
        for (std::size_t i = 0; i < mix->topics.size() && round.size() < 3; ++i) {
            auto& topic = mix->topics[(mix->next + i) % mix->topics.size()];
            if (topic.second != "-") {
                round.push_back(topic);
            }
        }
        mix->next += 3;
    }
    std::vector<std::optional<Result>> pages(round.size());
    std::vector<std::thread> threads;
    const auto fetch = [&](std::size_t i) {
        pages[i] = round[i].second.empty() ? session.youtube().search(round[i].first, cancel)
                                           : session.youtube().searchMore(round[i].second, cancel);
    };
    for (std::size_t i = 1; i < round.size(); ++i) {
        threads.emplace_back(fetch, i);
    }
    if (!round.empty()) {
        fetch(0);
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    youtube::VideoPage out;
    std::optional<core::Error> failure;
    std::size_t longest = 0;
    for (std::size_t i = 0; i < pages.size(); ++i) {
        std::string continuation = "-";
        if (pages[i] && pages[i]->ok()) {
            keepVideos(pages[i]->value().items);
            longest = std::max(longest, pages[i]->value().items.size());
            continuation = pages[i]->value().continuation.empty() ? "-" : pages[i]->value().continuation;
        } else if (pages[i]) {
            failure = pages[i]->error();
            continue;
        }
        std::lock_guard<std::mutex> lock(mix->mutex);
        for (auto& topic : mix->topics) {
            if (topic.first == round[i].first) {
                topic.second = continuation;
            }
        }
    }
    for (std::size_t row = 0; row < longest; ++row) {
        for (auto& page : pages) {
            if (page && page->ok() && row < page->value().items.size()) {
                out.items.push_back(page->value().items[row]);
            }
        }
    }
    if (out.items.empty() && failure) {
        return *failure;
    }
    out.continuation = out.items.empty() ? std::string() : "mix";
    return out;
}

class AvatarTile : public Tap {
public:
    AvatarTile(const std::string& name, const std::string& url, bool fresh, std::function<void()> press)
        : Tap(std::move(press), ui::Axis::Column), fresh_(fresh) {
        width = ui::SizeSpec::fixed(112);
        gap = 8;
        padding = {6, 2, 6, 2};
        avatar_ = add<Avatar>(82.0f);
        avatar_->show(name, url);
        auto* label = add<ui::Label>(name, text(18));
        label->width = ui::SizeSpec::fill();
        label->align = ui::TextAlign::Center;
        label->color = ui::theme().textSecondary;
    }
    void draw(NVGcontext* vg) const override {
        Tap::draw(vg);
        if (fresh_) {
            nvgBeginPath(vg);
            nvgCircle(vg, avatar_->frame.right() - 8, avatar_->frame.bottom() - 8, 9);
            nvgFillColor(vg, nvgRGB(0x3E, 0xA6, 0xFF));
            nvgFill(vg);
        }
    }

private:
    Avatar* avatar_;
    bool fresh_;
};

class TabPage : public ShellScreen {
public:
    TabPage(AppSession& session, const std::string& title) : ShellScreen(session) {
        background = ui::theme().background;
        feed_ = add<Feed>(*this, Feed::Look::Cards);
        bar_ = add<TopBar>(session, title);
        feed_->onScroll = [this](float scroll) { bar_->follow(scroll); };
    }
    virtual void open() {}
    virtual void again() {
        if (feed_->scrolled() > 40) {
            feed_->toTop();
            bar_->follow(0);
        } else {
            reload();
        }
    }
    virtual void reload() {}
    TopBar* bar() const { return bar_; }

protected:
    void layout(ui::TextMetrics& metrics) override {
        feed_->topInset = bar_->tall();
        feed_->place({0, 0, frame.width, frame.height}, metrics);
        bar_->place({0, 0, frame.width, bar_->tall()}, metrics);
    }
    Feed* feed_;
    TopBar* bar_;
};

}  // namespace

TopBar::TopBar(AppSession& session, const std::string& title) : ui::Box(ui::Axis::Column), session_(session) {
    row_ = add<ui::Box>(ui::Axis::Row);
    row_->width = ui::SizeSpec::fill();
    row_->height = ui::SizeSpec::fixed(kBarHeight);
    row_->crossAlign = ui::CrossAlign::Center;
    row_->padding = {0, 8, 0, kSide};
    if (title.empty()) {
        auto* logo = row_->add<ui::Box>(ui::Axis::Row);
        logo->width = ui::SizeSpec::fill();
        logo->crossAlign = ui::CrossAlign::Center;
        logo->gap = 10;
        logo->add<IconPicture>("ondemand_video", 48.0f, ui::Color{0xFF, 0x00, 0x33, 0xFF});
        logo->add<ui::Label>("Playtube", text(34, ui::FontWeight::Bold));
    } else {
        auto* label = row_->add<ui::Label>(title, text(32, ui::FontWeight::Bold));
        label->width = ui::SizeSpec::fill();
    }
    AppSession* shared = &session;
    bell_ = row_->add<IconTap>("notifications_none", [shared] { openNotificationsPage(*shared); }, 42.0f, 78.0f);
    row_->add<IconTap>("search", [shared] { openSearchPage(*shared); }, 44.0f, 78.0f);
    refresh();
}

void TopBar::refresh() { bell_->setDot(session_.news().subscriptionsHaveNew()); }

void TopBar::follow(float scroll) {
    const float delta = scroll - last_;
    last_ = scroll;
    const float before = hidden_;
    hidden_ = scroll <= 0 ? 0 : std::clamp(hidden_ + delta, 0.0f, kBarHeight);
    if (hidden_ != before) {
        row_->shiftY = -hidden_;
        row_->opacity = std::clamp(1 - hidden_ / kBarHeight * 1.4f, 0.0f, 1.0f);
        ui::context().redrawNextFrame = true;
    }
}

void TopBar::layout(ui::TextMetrics& metrics) {
    padding = {ui::viewport().safe.top, ui::viewport().safe.right, 0, ui::viewport().safe.left};
    ui::Box::layout(metrics);
}

void TopBar::draw(NVGcontext* vg) const {
    nvgBeginPath(vg);
    nvgRect(vg, 0, 0, frame.width, frame.height - hidden_);
    const ui::Color back = ui::theme().background;
    nvgFillColor(vg, nvgRGB(back.r, back.g, back.b));
    nvgFill(vg);
    drawChildren(vg);
}

class Dock::Item : public Tap {
public:
    Item(std::string icon, std::string filled, const std::string& name, std::function<void()> press)
        : Tap(std::move(press), ui::Axis::Column), icon_(std::move(icon)), filled_(std::move(filled)) {
        width = ui::SizeSpec::fill();
        height = ui::SizeSpec::fill();
        align = ui::Align::Center;
        gap = 3;
        picture_ = add<IconPicture>(icon_, 42.0f);
        label_ = add<ui::Label>(name, text(18));
    }
    void show(bool selected, bool dark) {
        picture_->setIcon(selected ? filled_ : icon_);
        const ui::Color ink = dark ? ui::Color{255, 255, 255, 255} : ui::theme().text;
        picture_->color = selected ? ink : ui::withAlpha(ink, 0xB0);
        label_->color = picture_->color;
        markDirty();
    }
    void setDot(bool dot) {
        if (dot != dot_) {
            dot_ = dot;
            markDirty();
        }
    }
    void draw(NVGcontext* vg) const override {
        Tap::draw(vg);
        if (dot_) {
            nvgBeginPath(vg);
            nvgCircle(vg, picture_->frame.right() + 2, picture_->frame.y + 5, 7);
            nvgFillColor(vg, nvgRGB(0xFF, 0, 0x33));
            nvgFill(vg);
        }
    }

private:
    std::string icon_;
    std::string filled_;
    IconPicture* picture_;
    ui::Label* label_;
    bool dot_ = false;
};

Dock::Dock(AppSession& session) : ui::Box(ui::Axis::Row), session_(session) {
    gDock = this;
    name = "dock";
    touchable = true;
    width = ui::SizeSpec::fill();
    settle();
    const auto item = [this](const char* icon, const char* filled, const char* label, MainTab tab) {
        items_.push_back(add<Item>(icon, filled, label, [tab] { openMainTab(tab); }));
    };
    item("home_outline", "home", "Home", MainTab::Home);
    item("shorts_outline", "shorts", "Shorts", MainTab::Shorts);
    item("subscriptions_outline", "subscriptions", "Subscriptions", MainTab::Subscriptions);
    item("account_circle_outline", "account_circle", "You", MainTab::You);
    select(MainTab::Home);
}

Dock::~Dock() {
    if (gDock == this) {
        gDock = nullptr;
    }
}

void Dock::settle() {
    const float tall = dockHeight();
    const ui::Insets safe = ui::viewport().safe;
    height = ui::SizeSpec::fixed(tall);
    margin.top = ui::viewport().size.height - tall;
    padding = {0, safe.right, safe.bottom, safe.left};
    markDirty();
}

void settleDock() {
    if (gDock != nullptr) {
        gDock->settle();
    }
}

void Dock::select(MainTab tab) {
    tab_ = tab;
    for (std::size_t i = 0; i < items_.size(); ++i) {
        items_[i]->show(static_cast<std::size_t>(tab) == i, tab == MainTab::Shorts);
    }
    refresh();
}

void Dock::refresh() { items_[2]->setDot(session_.news().subscriptionsHaveNew()); }

void Dock::draw(NVGcontext* vg) const {
    const bool dark = tab_ == MainTab::Shorts;
    const ui::Color back = dark ? ui::Color{0, 0, 0, 255} : ui::theme().background;
    nvgBeginPath(vg);
    nvgRect(vg, 0, 0, frame.width, frame.height);
    nvgFillColor(vg, nvgRGB(back.r, back.g, back.b));
    nvgFill(vg);
    nvgBeginPath(vg);
    nvgRect(vg, 0, 0, frame.width, 1);
    nvgFillColor(vg, ui::nvgColor(faint()));
    nvgFill(vg);
    drawChildren(vg);
}

class MainScreen::HomeTab : public TabPage {
public:
    explicit HomeTab(AppSession& session) : TabPage(session, "") {
        auto chips = std::make_unique<HScroll>();
        chips->margin = {4, 0, 16, 0};
        chips_ = chips.get();
        feed_->addHeader(std::move(chips));
        feed_->emptyText = "Nothing here. Pull down to try again.";
        build();
    }

    void open() override {
        if (!opened_) {
            opened_ = true;
            fetch();
        }
    }
    void reload() override {
        session_.dropKeptHome();
        mix_.reset();
        fetch();
    }
    void rebuild() {
        build();
        opened_ = false;
        open();
    }

private:
    void build() {
        chips_->row()->clearChildren();
        chips_->row()->add<Chip>("", [this] { openExplorePage(session_, "", ""); }, "explore");
        names_ = {""};
        for (const std::string& topic : homeTopics(session_)) {
            names_.push_back(topic);
        }
        chosen_ = std::min(chosen_, names_.size() - 1);
        for (std::size_t i = 0; i < names_.size(); ++i) {
            auto* chip = chips_->row()->add<Chip>(names_[i].empty() ? "All" : names_[i], [this, i] { choose(i); });
            chip->setSelected(i == chosen_);
        }
    }

    void choose(std::size_t index) {
        if (index == chosen_) {
            feed_->toTop();
            return;
        }
        chosen_ = index;
        const auto& chips = chips_->row()->children();
        for (std::size_t i = 1; i < chips.size(); ++i) {
            static_cast<Chip*>(chips[i].get())->setSelected(i - 1 == index);
        }
        fetch();
    }

    void fetch() {
        AppSession* session = &session_;
        const std::string topic = names_[chosen_];
        if (!topic.empty()) {
            feed_->load(
                [session, topic](const core::CancelToken& cancel) {
                    auto page = session->youtube().search(topic, cancel);
                    if (page.ok()) {
                        keepVideos(page.value().items);
                    }
                    return page;
                },
                [session](const std::string& token, const core::CancelToken& cancel) {
                    auto page = session->youtube().searchMore(token, cancel);
                    if (page.ok()) {
                        keepVideos(page.value().items);
                    }
                    return page;
                });
            return;
        }
        if (session_.account().signedIn()) {
            feed_->load(kept(session_, "home/phone", signedInFeed(session_, "FEwhat_to_watch")), signedInFeedMore(session_));
            return;
        }
        auto mix = std::make_shared<Mix>();
        for (const std::string& name : homeTopics(session_)) {
            mix->topics.emplace_back(name, std::string());
        }
        static std::mt19937 random{std::random_device{}()};
        std::shuffle(mix->topics.begin(), mix->topics.end(), random);
        mix_ = mix;
        feed_->load([session, mix](const core::CancelToken& cancel) { return mixed(*session, mix, cancel); },
                    [session, mix](const std::string&, const core::CancelToken& cancel) { return mixed(*session, mix, cancel); });
    }

    HScroll* chips_;
    std::vector<std::string> names_;
    std::size_t chosen_ = 0;
    std::shared_ptr<Mix> mix_;
    bool opened_ = false;
};

class MainScreen::SubscriptionsTab : public TabPage {
public:
    explicit SubscriptionsTab(AppSession& session) : TabPage(session, "Subscriptions") {
        auto header = std::make_unique<ui::Box>(ui::Axis::Column);
        header->width = ui::SizeSpec::fill();
        header->gap = 10;
        header->margin.bottom = 14;
        invitation_ = header->add<ui::Box>(ui::Axis::Column);
        invitation_->width = ui::SizeSpec::fill();
        invitation_->padding = {14, kSide, 14, kSide};
        invitation_->gap = 18;
        inviteText_ = invitation_->add<ui::Label>("", text(24));
        inviteText_->maxLines = 0;
        inviteText_->width = ui::SizeSpec::fill();
        auto* signIn = invitation_->add<Chip>("Sign in", [this] { openSignInPage(session_); }, "person");
        signIn->setSelected(true);
        channels_ = header->add<HScroll>();
        channels_->row()->gap = 2;
        channels_->row()->crossAlign = ui::CrossAlign::Start;
        filters_ = header->add<HScroll>();
        for (const char* name : {"All", "Today", "Videos", "Shorts", "Live", "Continue watching", "Unwatched"}) {
            filters_->row()->add<Chip>(name, [this, index = filters_->row()->children().size()] { choose(index); });
        }
        filters_->row()->add<Chip>("All channels", [this] { openChannels(); }, "view_list");
        feed_->addHeader(std::move(header));
        feed_->emptyText = "New videos from the channels you subscribe to show up here.";
        feed_->onPage = [this](const youtube::VideoPage& page) { paged(page); };
        choose(0);
    }

    void open() override {
        const bool signedIn = session_.account().signedIn();
        const std::size_t count = session_.library().channels().size();
        const bool changed = signedIn != signedIn_ || (!signedIn && count != count_);
        if (!opened_ || changed || (signedIn && !session_.isKept(AppSession::kSubscriptionsKey))) {
            opened_ = true;
            fetch();
        }
        session_.news().visitSubscriptions();
        if (gDock != nullptr) {
            gDock->refresh();
        }
    }
    void reload() override {
        session_.dropKeptSubscriptions();
        fetch();
    }

private:
    void choose(std::size_t index) {
        const auto& chips = filters_->row()->children();
        for (std::size_t i = 0; i + 1 < chips.size(); ++i) {
            static_cast<Chip*>(chips[i].get())->setSelected(i == index);
        }
        AppSession* session = &session_;
        feed_->shelf = index != 3;
        switch (index) {
        case 1:
            feed_->filter([](const youtube::Video& v) {
                return v.live || v.publishedText.find("hour") != std::string::npos ||
                       v.publishedText.find("minute") != std::string::npos || v.publishedText.find("second") != std::string::npos ||
                       v.publishedText.find("just now") != std::string::npos;
            });
            break;
        case 2:
            feed_->filter([](const youtube::Video& v) { return !v.isShort && !v.live; });
            break;
        case 3:
            feed_->filter([](const youtube::Video& v) { return v.isShort; });
            break;
        case 4:
            feed_->filter([](const youtube::Video& v) { return v.live; });
            break;
        case 5:
            feed_->filter([session](const youtube::Video& v) {
                const int percent = std::max(v.percentWatched, session->progress().percent(v.id));
                return percent > 0 && percent < 95;
            });
            break;
        case 6:
            feed_->filter([session](const youtube::Video& v) { return std::max(v.percentWatched, session->progress().percent(v.id)) <= 0; });
            break;
        default:
            feed_->filter({});
            break;
        }
    }

    void fetch() {
        signedIn_ = session_.account().signedIn();
        count_ = session_.library().channels().size();
        const bool nothing = !signedIn_ && count_ == 0;
        invitation_->visible = !signedIn_;
        inviteText_->setText(nothing ? "Sign in for your YouTube subscriptions, or subscribe to channels here without an account."
                                     : "Subscriptions kept on this phone.");
        filters_->visible = channels_->visible = !nothing;
        if (nothing) {
            feed_->clear();
            return;
        }
        if (!signedIn_) {
            session_.stopLocalNews();
            std::vector<youtube::Channel> channels;
            for (const LocalChannel& channel : session_.library().channels()) {
                youtube::Channel one;
                one.id = channel.id;
                one.name = channel.name;
                one.avatar = channel.avatar;
                channels.push_back(std::move(one));
            }
            showChannels(std::move(channels));
            feed_->load(localSubscriptionsFeed(session_), {});
            return;
        }
        feed_->load(kept(session_, AppSession::kSubscriptionsKey, signedInFeed(session_, "FEsubscriptions")), signedInFeedMore(session_));
        AppSession* session = &session_;
        const core::CancelToken cancel = token_;
        if (auto known = session_.keptChannels()) {
            showChannels(std::move(*known));
            return;
        }
        run<core::Result<std::vector<youtube::Channel>>>(
            [session, cancel] {
                return session->signedIn<std::vector<youtube::Channel>>(
                    [&](const std::string& token) { return session->youtube().subscribedChannels(token, cancel); }, cancel);
            },
            [this](core::Result<std::vector<youtube::Channel>> channels) {
                if (channels.ok()) {
                    session_.keepChannels(channels.value());
                    showChannels(std::move(channels.value()));
                } else {
                    PF_LOG_WARN("subscriptions: channels: %s", channels.error().message.c_str());
                }
            });
    }

    void paged(const youtube::VideoPage& page) {
        session_.noteSubscriptionsFeed(page, signedIn_);
        session_.news().visitSubscriptions();
        youtube::orderByNewestVideo(all_, page.items);
        showChannels(std::move(all_));
    }

    void showChannels(std::vector<youtube::Channel> channels) {
        all_ = std::move(channels);
        channels_->row()->clearChildren();
        channels_->visible = !all_.empty();
        std::size_t shown = 0;
        for (const youtube::Channel& channel : all_) {
            if (++shown > 40) {
                break;
            }
            const std::string name = core::withoutEmoji(channel.name.empty() ? channel.id : channel.name);
            channels_->row()->add<AvatarTile>(name, channel.avatar, session_.news().channelHasNew(channel.id, channel.name),
                                              [this, id = channel.id, name] { openChannelPage(session_, id, name); });
        }
        feed_->reload();
    }

    void openChannels() {
        auto list = std::make_unique<ui::Box>(ui::Axis::Column);
        list->width = ui::SizeSpec::fill();
        std::vector<youtube::Channel> sorted = all_;
        std::sort(sorted.begin(), sorted.end(), [](const youtube::Channel& a, const youtube::Channel& b) { return a.name < b.name; });
        for (const youtube::Channel& channel : sorted) {
            auto* row = list->add<Tap>([this, id = channel.id, name = channel.name] {
                closeSheet();
                openChannelPage(session_, id, name);
            });
            row->width = ui::SizeSpec::fill();
            row->padding = {10, kSide, 10, kSide};
            row->gap = 20;
            auto* avatar = row->add<Avatar>(64.0f);
            avatar->show(channel.name, channel.avatar);
            auto* label = row->add<ui::Label>(core::withoutEmoji(channel.name.empty() ? channel.id : channel.name), text(25));
            label->width = ui::SizeSpec::fill();
        }
        openSheet("All channels", std::move(list), 0.88f);
    }

    ui::Box* invitation_;
    ui::Label* inviteText_;
    HScroll* channels_;
    HScroll* filters_;
    std::vector<youtube::Channel> all_;
    std::size_t count_ = 0;
    bool signedIn_ = false;
    bool opened_ = false;
};

class MainScreen::YouTab : public TabPage {
public:
    explicit YouTab(AppSession& session) : TabPage(session, "You") {
        auto column = std::make_unique<ui::Box>(ui::Axis::Column);
        column->width = ui::SizeSpec::fill();
        column_ = column.get();
        feed_->addHeader(std::move(column));
        feed_->canRefresh = false;
        feed_->onRefresh = nullptr;
        feed_->emptyText.clear();
    }

    void open() override { build(); }
    void reload() override {
        session_.dropKept("library/");
        build();
    }

private:
    ui::Box* shelf(const std::string& name, std::function<void()> all) {
        auto* section = column_->add<ui::Box>(ui::Axis::Column);
        section->width = ui::SizeSpec::fill();
        section->gap = 12;
        section->margin.bottom = 26;
        auto* head = section->add<Tap>(std::move(all));
        head->width = ui::SizeSpec::fill();
        head->padding = {10, kSide, 10, kSide};
        auto* label = head->add<ui::Label>(name, text(28, ui::FontWeight::Bold));
        label->width = ui::SizeSpec::fill();
        head->add<IconPicture>("chevron_right", 40.0f);
        auto* row = section->add<HScroll>();
        row->row()->crossAlign = ui::CrossAlign::Start;
        return row->row();
    }

    void fill(ui::Box* row, const std::string& key, const std::function<Result(const core::CancelToken&)>& first) {
        ui::View* section = row->parent()->parent();
        section->visible = false;
        const unsigned generation = generation_;
        const core::CancelToken cancel = token_;
        const auto load = kept(session_, key, first);
        run<Result>([load, cancel] { return load(cancel); },
                    [this, generation, row, section](Result page) {
                        if (generation != generation_ || !page.ok()) {
                            return;
                        }
                        std::size_t count = 0;
                        for (const youtube::Video& video : page.value().items) {
                            if (++count > 14) {
                                break;
                            }
                            row->add<MiniCard>(session_, video);
                        }
                        section->visible = count > 0;
                        feed_->reload();
                    });
    }

    void build() {
        ++generation_;
        column_->clearChildren();
        const bool signedIn = session_.account().signedIn();
        const std::string name = signedIn ? (session_.account().name().empty() ? "Your account" : session_.account().name()) : "Not signed in";
        auto* who = column_->add<ui::Box>(ui::Axis::Row);
        who->width = ui::SizeSpec::fill();
        who->padding = {16, kSide, 22, kSide};
        who->gap = 22;
        who->crossAlign = ui::CrossAlign::Center;
        auto* avatar = who->add<Avatar>(104.0f);
        avatar->show(incognito() ? "?" : name, "");
        auto* texts = who->add<ui::Box>(ui::Axis::Column);
        texts->width = ui::SizeSpec::fill();
        texts->gap = 10;
        auto* label = texts->add<ui::Label>(incognito() ? "Incognito" : name, text(34, ui::FontWeight::Bold));
        label->width = ui::SizeSpec::fill();
        auto* chips = texts->add<ui::Box>(ui::Axis::Row);
        chips->gap = 12;
        if (signedIn) {
            chips->add<Chip>("Sign out", [this] {
                openConfirm("Sign out?", "", "Sign out", [this] { signOut(session_); });
            });
        } else {
            chips->add<Chip>("Sign in", [this] { openSignInPage(session_); }, "person");
        }
        chips->add<Chip>(incognito() ? "Leave incognito" : "Incognito", [this] {
            setIncognito(!incognito());
            toast(incognito() ? "Incognito: nothing is saved to history" : "Incognito off");
            build();
        }, "visibility_off");

        if (!incognito()) {
            ui::Box* history = shelf("History", [this] { openHistoryPage(session_); });
            if (signedIn) {
                fill(history, "library/FEhistory", signedInFeed(session_, "FEhistory"));
            } else {
                std::size_t count = 0;
                for (const LocalWatch& watch : session_.library().watched()) {
                    if (++count > 14) {
                        break;
                    }
                    history->add<MiniCard>(session_, watch.video);
                }
                history->parent()->parent()->visible = count > 0;
            }
        }
        if (signedIn) {
            fill(shelf("Playlists", [this] { openPlaylistsPage(session_); }), "library/FEplaylist_aggregation",
                 signedInFeed(session_, "FEplaylist_aggregation"));
        }
        const auto row = [this](const char* icon, const char* title, const std::string& note, std::function<void()> press) {
            column_->add<MenuRow>(icon, title, note, std::move(press));
        };
        std::size_t done = 0;
        for (const Download& one : session_.downloads().list()) {
            done += one.state == DownloadState::Done ? 1 : 0;
        }
        row("file_download", "Downloads", done > 0 ? std::to_string(done) + (done == 1 ? " video" : " videos") : "", [this] { openDownloadsPage(session_); });
        if (signedIn) {
            row("thumb_up_off_alt", "Liked videos", "", [this] {
                youtube::Video list;
                list.id = "LL";
                list.title = "Liked videos";
                list.playlist = true;
                openPlaylistPage(session_, list);
            });
            row("watch_later", "Watch later", "", [this] {
                youtube::Video list;
                list.id = "WL";
                list.title = "Watch later";
                list.playlist = true;
                openPlaylistPage(session_, list);
            });
        }
        row("explore", "Explore", "", [this] { openExplorePage(session_, "", ""); });
        row("settings", "Settings", "", [this] { openSettingsPage(session_); });
        feed_->reload();
    }

    ui::Box* column_;
    unsigned generation_ = 0;
};

MainScreen* MainScreen::current() { return gMain; }

MainScreen::MainScreen(AppSession& session) : ShellScreen(session) {
    gMain = this;
    name = "main";
    hidesHints = true;
    enterRise = 0;
    home_ = add<HomeTab>(session);
    shorts_ = add<ShortsPage>(session, nullptr, 0, true);
    subscriptions_ = add<SubscriptionsTab>(session);
    you_ = add<YouTab>(session);
    for (const auto& child : children()) {
        child->visible = child.get() == home_;
    }
    bind(platform::Action::Back, "", [this] {
        if (tab_ != MainTab::Home) {
            select(MainTab::Home);
            return true;
        }
        return false;
    });
    if (ui::Application* app = ui::Application::current()) {
        app->setDock(std::make_unique<Dock>(session));
    }
}

MainScreen::~MainScreen() {
    if (gMain == this) {
        gMain = nullptr;
    }
}

void MainScreen::onShow() {
    shown_ = true;
    if (tab_ == MainTab::Shorts && !playerOpen()) {
        shorts_->setActive(true);
    } else {
        for (TabPage* page : {static_cast<TabPage*>(home_), static_cast<TabPage*>(subscriptions_), static_cast<TabPage*>(you_)}) {
            if (page->visible) {
                page->open();
            }
        }
    }
    syncBars();
}

void MainScreen::onHide() {
    shown_ = false;
    shorts_->setActive(false);
}

void MainScreen::select(MainTab tab) {
    TabPage* pages[] = {home_, nullptr, subscriptions_, you_};
    if (tab == tab_ && shown_) {
        if (tab == MainTab::Shorts) {
            shorts_->isTab() && ShortsPage::active() == shorts_ ? shorts_->refresh() : shorts_->setActive(true);
        } else {
            pages[static_cast<int>(tab)]->again();
        }
        return;
    }
    tab_ = tab;
    home_->visible = tab == MainTab::Home;
    shorts_->visible = tab == MainTab::Shorts;
    subscriptions_->visible = tab == MainTab::Subscriptions;
    you_->visible = tab == MainTab::You;
    if (gDock != nullptr) {
        gDock->select(tab);
    }
    shorts_->setActive(tab == MainTab::Shorts && shown_);
    if (TabPage* page = pages[static_cast<int>(tab)]; page != nullptr && shown_) {
        page->open();
        page->bar()->refresh();
    }
    markDirty();
    syncBars();
}

void MainScreen::reload() {
    home_->rebuild();
    if (tab_ == MainTab::Subscriptions) {
        subscriptions_->reload();
    } else if (tab_ == MainTab::You) {
        you_->reload();
    }
}

std::unique_ptr<ui::Screen> makeMain(AppSession& session) { return std::make_unique<MainScreen>(session); }

MainTab currentMainTab() { return gMain != nullptr ? gMain->tab() : MainTab::Home; }

void popToMain() {
    ui::Application* app = ui::Application::current();
    if (app != nullptr && app->depth() > 1) {
        dropTextBox();
    }
    while (app != nullptr && app->depth() > 1) {
        app->pop();
    }
}

void openMainTab(MainTab tab) {
    if (gMain == nullptr) {
        return;
    }
    const bool deeper = ui::Application::current() != nullptr && ui::Application::current()->depth() > 1;
    if (deeper) {
        popToMain();
        if (tab == gMain->tab()) {
            return;
        }
    }
    gMain->select(tab);
}

void reloadMain(AppSession& session) {
    (void)session;
    if (gMain != nullptr) {
        gMain->reload();
    }
}

}  // namespace playtube::app::phone
