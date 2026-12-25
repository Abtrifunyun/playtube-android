#include <nanovg.h>

#include <algorithm>
#include <memory>
#include <utility>

#include "app/phone/cards.hpp"
#include "app/phone/feed.hpp"
#include "app/phone/panels.hpp"
#include "app/phone/phone.hpp"
#include "app/phone/search.hpp"
#include "app/phone/sections.hpp"
#include "app/shell/cards.hpp"
#include "app/shell/chrome.hpp"
#include "app/shell/video_pages.hpp"
#include "core/log.hpp"
#include "core/utf.hpp"
#include "platform/android/bridge.hpp"
#include "youtube/links.hpp"

namespace playtube::app::phone {

namespace bridge = platform::bridge;

namespace {

SearchPage* gSearch = nullptr;

using VideoResult = core::Result<youtube::VideoPage>;

}  // namespace

Page::Page(AppSession& session, const std::string& title, bool backButton) : ShellScreen(session) {
    background = ui::theme().background;
    hidesHints = true;
    enterRise = 40;
    column_ = add<ui::Box>(ui::Axis::Column);
    column_->width = ui::SizeSpec::fill();
    column_->height = ui::SizeSpec::fill();
    bar_ = column_->add<ui::Box>(ui::Axis::Row);
    bar_->width = ui::SizeSpec::fill();
    bar_->height = ui::SizeSpec::fixed(kBarHeight);
    bar_->crossAlign = ui::CrossAlign::Center;
    bar_->padding = {0, 8, 0, 8};
    bar_->gap = 6;
    if (backButton) {
        bar_->add<IconTap>("arrow_back", [] {
            if (ui::Application* app = ui::Application::current()) {
                app->backPressed();
            }
        }, 42.0f, 76.0f);
    }
    title_ = bar_->add<ui::Label>(core::withoutEmoji(title), text(29, ui::FontWeight::SemiBold));
    title_->width = ui::SizeSpec::fill();
}

void Page::setTitle(const std::string& title) { title_->setText(core::withoutEmoji(title)); }

void Page::addBarIcon(const std::string& icon, std::function<void()> press) {
    bar_->add<IconTap>(icon, std::move(press), 42.0f, 76.0f);
}

void Page::setBarShown(bool shown) { bar_->visible = shown; }

void Page::layout(ui::TextMetrics& metrics) {
    const ui::Insets safe = ui::viewport().safe;
    column_->padding = {safe.top, 0, 0, 0};
    bar_->margin = {0, safe.right, 0, safe.left};
    ui::Stack::layout(metrics);
}

namespace {

class FeedPage : public Page {
public:
    FeedPage(AppSession& session, const std::string& title, Feed::Look look) : Page(session, title) {
        feed_ = column_->add<Feed>(*this, look);
        addBarIcon("search", [this] { openSearchPage(session_); });
    }
    Feed& feed() { return *feed_; }

protected:
    Feed* feed_;
};

class PostCard : public ui::Box {
public:
    PostCard(AppSession& session, const youtube::Post& post, bool whole) : ui::Box(ui::Axis::Column) {
        width = ui::SizeSpec::fill();
        padding = {20, kSide, 20, kSide};
        gap = 14;
        auto* head = add<ui::Box>(ui::Axis::Row);
        head->width = ui::SizeSpec::fill();
        head->crossAlign = ui::CrossAlign::Center;
        head->gap = 14;
        auto* avatar = head->add<Avatar>(56.0f);
        avatar->show(post.author, post.avatar);
        auto* name = head->add<ui::Label>(core::withoutEmoji(post.author) + " \xC2\xB7 " + post.publishedText, text(21));
        name->width = ui::SizeSpec::fill();
        name->color = ui::theme().textSecondary;
        AppSession* shared = &session;
        const auto body = [this](const std::string& words, int lines) {
            if (words.empty()) {
                return;
            }
            auto* label = add<ui::Label>(core::withoutEmoji(words), text(24));
            label->width = ui::SizeSpec::fill();
            label->maxLines = lines;
        };
        body(post.text, whole ? 0 : 8);
        if (!post.sharedText.empty()) {
            body(post.sharedAuthor + ": " + post.sharedText, whole ? 0 : 4);
        }
        if (!post.images.empty()) {
            auto* row = add<HScroll>();
            row->margin = {0, -kSide, 0, -kSide};
            for (const std::string& url : post.images) {
                auto* image = row->row()->add<ui::ImageView>();
                image->width = ui::SizeSpec::fixed(post.images.size() == 1 ? 676 : 460);
                image->height = ui::SizeSpec::fixed(post.images.size() == 1 ? 520 : 460);
                image->cornerRadius = 18;
                image->setUrl(url);
            }
        }
        for (const youtube::PollChoice& choice : post.poll) {
            auto* row = add<ui::Box>(ui::Axis::Row);
            row->width = ui::SizeSpec::fill();
            row->padding = {16, 20, 16, 20};
            row->cornerRadius = 14;
            row->background = faint();
            auto* label = row->add<ui::Label>(core::withoutEmoji(choice.text), text(23));
            label->width = ui::SizeSpec::fill();
            label->maxLines = 3;
            row->add<ui::Label>(choice.percentText, text(22, ui::FontWeight::SemiBold));
        }
        if (!post.pollVotesText.empty()) {
            auto* label = add<ui::Label>(post.pollVotesText, text(20));
            label->color = ui::theme().textSecondary;
        }
        for (const youtube::Video& video : post.attached) {
            auto* card = add<SmallCard>(session);
            card->padding = {0, 0, 0, 0};
            card->width = ui::SizeSpec::fill();
            card->show(video);
            card->onPress = [shared, video] { video.playlist ? openPlaylistPage(*shared, video) : play(*shared, video); };
            card->onMenu = [shared, video] { videoMenu(*shared, video); };
        }
        auto* actions = add<ui::Box>(ui::Axis::Row);
        actions->gap = 14;
        actions->add<Chip>(post.likesText.empty() ? "Like" : post.likesText, [shared] { signedInOrAsk(*shared, "Sign in to like posts"); }, "thumb_up_off_alt");
        std::string comments = post.commentsText.empty() ? "Comments" : post.commentsText;
        actions->add<Chip>(comments, [shared, params = post.detailParams] { openPostComments(*shared, params); }, "chat_bubble_outline");
        actions->add<Chip>("", [id = post.id] { share("https://www.youtube.com/post/" + id, "Post"); }, "share");
    }
};

class ChannelPage : public Page {
public:
    ChannelPage(AppSession& session, std::string id, const std::string& name) : Page(session, name), id_(std::move(id)), name_(name) {
        addBarIcon("search", [this] {
            askText("Search " + name_, {}, "Search this channel", [this](const std::string& words) {
                if (!words.empty()) {
                    searchHere(words);
                }
            });
        });
        addBarIcon("more_vert", [this] { menu(); });
        feed_ = column_->add<Feed>(*this, Feed::Look::Cards);
        feed_->emptyText = "Nothing in this tab.";
        auto head = std::make_unique<ui::Box>(ui::Axis::Column);
        head->width = ui::SizeSpec::fill();
        banner_ = head->add<ui::ImageView>();
        banner_->cornerRadius = 0;
        banner_->width = ui::SizeSpec::fill();
        banner_->height = ui::SizeSpec::fixed(120);
        banner_->visible = false;
        auto* who = head->add<ui::Box>(ui::Axis::Row);
        who->width = ui::SizeSpec::fill();
        who->padding = {22, kSide, 12, kSide};
        who->gap = 24;
        who->crossAlign = ui::CrossAlign::Center;
        avatar_ = who->add<Avatar>(124.0f);
        avatar_->show(name_, "");
        auto* texts = who->add<ui::Box>(ui::Axis::Column);
        texts->width = ui::SizeSpec::fill();
        texts->gap = 6;
        title_ = texts->add<ui::Label>(core::withoutEmoji(name_), text(36, ui::FontWeight::Bold));
        title_->maxLines = 2;
        title_->width = ui::SizeSpec::fill();
        details_ = texts->add<ui::Label>("", text(kMetaSize));
        details_->maxLines = 3;
        details_->width = ui::SizeSpec::fill();
        details_->color = ui::theme().textSecondary;
        auto* about = head->add<Tap>([this] { openAbout(); });
        about->width = ui::SizeSpec::fill();
        about->padding = {8, kSide, 14, kSide};
        description_ = about->add<ui::Label>("", text(22));
        description_->maxLines = 2;
        description_->width = ui::SizeSpec::fill();
        description_->color = ui::theme().textSecondary;
        about->add<IconPicture>("chevron_right", 34.0f, ui::theme().textSecondary);
        about->visible = false;
        auto* buttons = head->add<ui::Box>(ui::Axis::Row);
        buttons->padding = {0, kSide, 18, kSide};
        buttons->gap = 14;
        buttons->crossAlign = ui::CrossAlign::Center;
        subscribe_ = buttons->add<Chip>("Subscribe", [this] { toggle(); });
        subscribe_->cornerRadius = 30;
        bell_ = buttons->add<Chip>("", [this] { chooseBell(session_, id_); }, "notifications_none");
        bell_->cornerRadius = 30;
        tabs_ = head->add<HScroll>();
        tabs_->margin.bottom = 12;
        for (const char* tab : {"Home", "Videos", "Shorts", "Live", "Playlists", "Posts"}) {
            tabs_->row()->add<Chip>(tab, [this, index = tabs_->row()->children().size()] { choose(index); });
        }
        sorts_ = head->add<HScroll>();
        sorts_->margin.bottom = 12;
        sorts_->visible = false;
        feed_->addHeader(std::move(head));
        auto body = std::make_unique<ui::Box>(ui::Axis::Column);
        body->width = ui::SizeSpec::fill();
        body_ = body.get();
        feed_->addHeader(std::move(body));
        subscribed_ = !session_.account().signedIn() && session_.library().follows(id_);
        showSubscription();
        choose(0);
    }

private:
    void showSubscription() {
        subscribe_->setLabel(subscribed_ ? "Subscribed" : "Subscribe");
        subscribe_->setSelected(!subscribed_);
        bell_->visible = subscribed_ && session_.account().signedIn();
        feed_->reload();
    }

    void apply(const youtube::Channel& channel) {
        if (!channel.name.empty()) {
            name_ = channel.name;
            setTitle(name_);
            title_->setText(core::withoutEmoji(name_));
        }
        if (!channel.avatar.empty()) {
            picture_ = channel.avatar;
        }
        avatar_->show(name_, picture_);
        if (!channel.banner.empty()) {
            banner_->visible = true;
            banner_->setUrl(channel.banner);
        }
        std::string line = channel.handle;
        if (!channel.subscribersText.empty()) {
            line += (line.empty() ? "" : " \xC2\xB7 ") + channel.subscribersText;
        }
        if (!line.empty()) {
            details_->setText(line);
        }
        if (!channel.description.empty()) {
            description_->setText(core::withoutEmoji(channel.description));
        }
        description_->parent()->visible = !description_->text().empty() || !about_.empty();
        session_.news().channelOpened(id_, name_);
        feed_->reload();
    }

    void choose(std::size_t index) {
        tab_ = index;
        const auto& chips = tabs_->row()->children();
        for (std::size_t i = 0; i < chips.size(); ++i) {
            static_cast<Chip*>(chips[i].get())->setSelected(i == index);
        }
        body_->clearChildren();
        sorts_->visible = false;
        AppSession* session = &session_;
        const std::string id = id_;
        const auto more = [session](const std::string& token, const core::CancelToken& cancel) { return session->youtube().channelMore(token, cancel); };
        const unsigned generation = ++generation_;
        if (index == 0) {
            home(generation);
            return;
        }
        if (index == 5) {
            posts(generation, {});
            return;
        }
        if (index == 1) {
            feed_->load(
                [this, session, id, generation](const core::CancelToken& cancel) {
                    auto page = session->youtube().channel(id, cancel);
                    if (!page.ok()) {
                        return VideoResult(page.error());
                    }
                    if (ui::Application* app = ui::Application::current()) {
                        app->mainQueue().post([this, cancel, generation, channel = page.value().channel, sorts = page.value().sorts,
                                               about = page.value().aboutContinuation] {
                            if (!cancel.cancelled() && generation == generation_) {
                                about_ = about.empty() ? about_ : about;
                                apply(channel);
                                showSorts(sorts);
                            }
                        });
                    }
                    return VideoResult(std::move(page.value().videos));
                },
                more);
            return;
        }
        if (index == 4) {
            feed_->load([session, id](const core::CancelToken& cancel) { return session->youtube().channelPlaylists(id, cancel); },
                        [session](const std::string& token, const core::CancelToken& cancel) { return session->youtube().channelPlaylistsMore(token, cancel); });
            return;
        }
        const youtube::ChannelTab tab = index == 2 ? youtube::ChannelTab::Shorts : youtube::ChannelTab::Lives;
        feed_->shelf = index != 2;
        feed_->load([session, id, tab](const core::CancelToken& cancel) { return session->youtube().channelTab(id, tab, cancel); }, more);
    }

    void showSorts(const std::vector<youtube::SortChoice>& sorts) {
        sorts_->row()->clearChildren();
        for (std::size_t i = 0; i < sorts.size(); ++i) {
            auto* chip = sorts_->row()->add<Chip>(sorts[i].label, [this, i, token = sorts[i].token] {
                const auto& chips = sorts_->row()->children();
                for (std::size_t c = 0; c < chips.size(); ++c) {
                    static_cast<Chip*>(chips[c].get())->setSelected(c == i);
                }
                AppSession* session = &session_;
                feed_->load([session, token](const core::CancelToken& cancel) { return session->youtube().channelMore(token, cancel); },
                            [session](const std::string& next, const core::CancelToken& cancel) { return session->youtube().channelMore(next, cancel); });
            });
            chip->setSelected(sorts[i].selected || i == 0);
        }
        sorts_->visible = sorts.size() > 1;
        feed_->reload();
    }

    void home(unsigned generation) {
        feed_->shelf = true;
        AppSession* session = &session_;
        const std::string id = id_;
        feed_->load(
            [this, session, id, generation](const core::CancelToken& cancel) {
                auto page = session->youtube().channelHome(id, cancel);
                if (!page.ok()) {
                    return VideoResult(page.error());
                }
                youtube::VideoPage featured;
                featured.items = page.value().featured;
                if (ui::Application* app = ui::Application::current()) {
                    app->mainQueue().post([this, cancel, generation, home = std::move(page.value())]() mutable {
                        if (!cancel.cancelled() && generation == generation_) {
                            showHome(std::move(home));
                        }
                    });
                }
                return VideoResult(std::move(featured));
            },
            {});
        feed_->emptyText.clear();
        loadSubscription();
    }

    void showHome(youtube::ChannelHome home) {
        about_ = home.aboutContinuation;
        apply(home.channel);
        body_->clearChildren();
        AppSession* session = &session_;
        for (const youtube::Section& section : home.sections) {
            if (section.items.empty()) {
                continue;
            }
            addSection(session_, *body_, section, [this, session, section] {
                if (section.browseId.rfind("VL", 0) == 0) {
                    youtube::Video list;
                    list.id = section.browseId.substr(2);
                    list.title = section.title;
                    list.channelName = name_;
                    list.playlist = true;
                    openPlaylistPage(*session, list);
                } else if (!section.items.empty() && section.items.front().isShort) {
                    choose(2);
                } else if (!section.items.empty() && section.items.front().playlist) {
                    choose(4);
                } else {
                    choose(1);
                }
            });
        }
        feed_->reload();
    }

    void posts(unsigned generation, const std::string& token) {
        AppSession* session = &session_;
        const std::string id = id_;
        if (token.empty()) {
            feed_->clear();
            auto* wait = body_->add<ui::Label>("Loading", text(24));
            wait->margin = {40, kSide, 40, kSide};
            wait->color = ui::theme().textSecondary;
            feed_->reload();
        }
        const core::CancelToken cancel = token_;
        run<core::Result<youtube::PostPage>>(
            [session, id, token, cancel] {
                return token.empty() ? session->youtube().channelPosts(id, cancel) : session->youtube().channelPostsMore(token, cancel);
            },
            [this, generation](core::Result<youtube::PostPage> page) {
                if (generation != generation_) {
                    return;
                }
                if (!body_->children().empty()) {
                    body_->takeChild(body_->children().back().get()).reset();
                }
                if (!page.ok() || page.value().items.empty()) {
                    auto* note = body_->add<ui::Label>(page.ok() ? "No posts." : errorText(page.error()), text(24));
                    note->margin = {40, kSide, 40, kSide};
                    note->maxLines = 4;
                    note->width = ui::SizeSpec::fill();
                    note->color = ui::theme().textSecondary;
                    feed_->reload();
                    return;
                }
                for (const youtube::Post& post : page.value().items) {
                    body_->add<PostCard>(session_, post, false);
                }
                auto* more = body_->add<ui::Box>(ui::Axis::Row);
                more->padding = {10, kSide, 40, kSide};
                if (!page.value().continuation.empty()) {
                    more->add<Chip>("More posts", [this, generation, next = page.value().continuation] { posts(generation, next); }, "expand_more");
                }
                feed_->reload();
            });
    }

    void searchHere(const std::string& words) {
        ++generation_;
        body_->clearChildren();
        sorts_->visible = false;
        for (const auto& chip : tabs_->row()->children()) {
            static_cast<Chip*>(chip.get())->setSelected(false);
        }
        AppSession* session = &session_;
        const std::string id = id_;
        feed_->emptyText = "No results for " + words;
        feed_->load([session, id, words](const core::CancelToken& cancel) { return session->youtube().channelSearch(id, words, cancel); },
                    [session](const std::string& token, const core::CancelToken& cancel) { return session->youtube().channelSearchMore(token, cancel); });
    }

    void loadSubscription() {
        if (!session_.account().signedIn() || asked_) {
            return;
        }
        asked_ = true;
        AppSession* session = &session_;
        const std::string id = id_;
        const core::CancelToken cancel = token_;
        run<int>(
            [session, id, cancel] {
                if (auto known = session->keptChannels()) {
                    return std::any_of(known->begin(), known->end(), [&](const youtube::Channel& c) { return c.id == id; }) ? 1 : 0;
                }
                auto all = session->signedIn<std::vector<youtube::Channel>>(
                    [&](const std::string& token) { return session->youtube().subscribedChannels(token, cancel); }, cancel);
                if (!all.ok()) {
                    return -1;
                }
                session->keepChannels(all.value());
                return std::any_of(all.value().begin(), all.value().end(), [&](const youtube::Channel& c) { return c.id == id; }) ? 1 : 0;
            },
            [this](int state) {
                if (state >= 0 && !changing_) {
                    subscribed_ = state == 1;
                    showSubscription();
                }
            });
    }

    void toggle() {
        if (changing_) {
            return;
        }
        if (subscribed_) {
            openConfirm("Unsubscribe from " + core::withoutEmoji(name_) + "?", {}, "Unsubscribe", [this] { change(false); });
        } else {
            change(true);
        }
    }

    void change(bool wanted) {
        if (!session_.account().signedIn()) {
            session_.followLocally({id_, name_, picture_}, wanted);
            subscribed_ = session_.library().follows(id_);
            toast(subscribed_ ? "Subscribed on this phone" : "Unsubscribed");
            showSubscription();
            return;
        }
        changing_ = true;
        AppSession* session = &session_;
        const std::string id = id_;
        run<core::Result<core::Unit>>(
            [session, id, wanted] {
                return session->signedIn<core::Unit>([&](const std::string& token) { return session->youtube().setSubscribed(id, wanted, token); });
            },
            [this, wanted](core::Result<core::Unit> done) {
                changing_ = false;
                if (!done.ok()) {
                    toast(errorText(done.error()));
                    return;
                }
                session_.dropKeptSubscriptions();
                subscribed_ = wanted;
                showSubscription();
            });
    }

    void openAbout() {
        if (about_.empty()) {
            showAbout({});
            return;
        }
        AppSession* session = &session_;
        const std::string token = about_;
        const core::CancelToken cancel = token_;
        run<core::Result<youtube::ChannelAbout>>([session, token, cancel] { return session->youtube().channelAbout(token, cancel); },
                                                 [this](core::Result<youtube::ChannelAbout> about) {
                                                     showAbout(about.ok() ? about.value() : youtube::ChannelAbout{});
                                                 });
    }

    void showAbout(const youtube::ChannelAbout& about) {
        auto column = std::make_unique<ui::Box>(ui::Axis::Column);
        column->width = ui::SizeSpec::fill();
        column->gap = 10;
        const std::string words = about.description.empty() ? description_->text() : core::withoutEmoji(about.description);
        auto* label = column->add<ui::Label>(words, text(24));
        label->maxLines = 0;
        label->width = ui::SizeSpec::fill();
        label->margin = {0, kSide + 4, 14, kSide + 4};
        AppSession* session = &session_;
        for (const youtube::ChannelLink& link : about.links) {
            column->add<MenuRow>("link", core::withoutEmoji(link.title), link.text, [session, url = link.url] {
                closeSheet();
                openLink(*session, url);
            });
        }
        const auto fact = [&](const char* icon, const std::string& value) {
            if (!value.empty()) {
                column->add<MenuRow>(icon, value, "", std::function<void()>{});
            }
        };
        fact("person", about.subscribersText);
        fact("video_library", about.videosText);
        fact("visibility", about.viewsText);
        fact("info", about.joinedText);
        fact("public", about.country);
        openSheet("About", std::move(column), 0.8f);
    }

    void menu() {
        AppSession* session = &session_;
        std::vector<MenuItem> items;
        items.push_back({"share", "Share channel", [id = id_, name = name_] { share("https://www.youtube.com/channel/" + id, name); }});
        items.push_back({"open_in_new", "Open in browser", [id = id_] { openInBrowser("https://www.youtube.com/channel/" + id); }});
        items.push_back({"add", "Add to Home topics", [session, name = name_] {
                             toast(addTopicTo(*session, name) ? "Added to Home" : "Home topics are full");
                         }});
        openMenu(name_, std::move(items));
    }

    std::string id_;
    std::string name_;
    std::string picture_;
    std::string about_;
    ui::ImageView* banner_;
    Avatar* avatar_;
    ui::Label* title_;
    ui::Label* details_;
    ui::Label* description_;
    Chip* subscribe_;
    Chip* bell_;
    HScroll* tabs_;
    HScroll* sorts_;
    ui::Box* body_;
    Feed* feed_;
    std::size_t tab_ = 0;
    unsigned generation_ = 0;
    bool subscribed_ = false;
    bool changing_ = false;
    bool asked_ = false;
};

class PlaylistPage : public Page {
public:
    PlaylistPage(AppSession& session, youtube::Video list) : Page(session, ""), list_(std::move(list)) {
        addBarIcon("share", [this] { shareVideo(list_); });
        addBarIcon("more_vert", [this] { menu(); });
        feed_ = column_->add<Feed>(*this, Feed::Look::Rows);
        feed_->shelf = false;
        feed_->emptyText = "This playlist is empty or private.";
        auto head = std::make_unique<ui::Box>(ui::Axis::Column);
        head->width = ui::SizeSpec::fill();
        head->padding = {8, kSide, 22, kSide};
        head->gap = 14;
        cover_ = head->add<ui::ImageView>();
        cover_->width = ui::SizeSpec::fill();
        cover_->height = ui::SizeSpec::fixed(340);
        cover_->cornerRadius = 20;
        cover_->setUrl(list_.thumbnail);
        cover_->visible = !list_.thumbnail.empty();
        name_ = head->add<ui::Label>(core::withoutEmoji(list_.title), text(36, ui::FontWeight::Bold));
        name_->maxLines = 3;
        name_->width = ui::SizeSpec::fill();
        details_ = head->add<ui::Label>("", text(kMetaSize));
        details_->width = ui::SizeSpec::fill();
        details_->color = ui::theme().textSecondary;
        auto* buttons = head->add<ui::Box>(ui::Axis::Row);
        buttons->gap = 14;
        buttons->margin.top = 6;
        auto* playAll = buttons->add<Chip>("Play all", [this] { start(false); }, "play_arrow");
        playAll->setSelected(true);
        buttons->add<Chip>("Shuffle", [this] { start(true); }, "shuffle");
        buttons->add<Chip>("Download", [this] {
            openConfirm("Download " + std::to_string(feed_->videos().size()) + " videos?", {}, "Download", [this] {
                for (const youtube::Video& video : feed_->videos()) {
                    downloadVideo(session_, video);
                }
            });
        }, "file_download");
        for (const auto& chip : buttons->children()) {
            chip->cornerRadius = 30;
        }
        feed_->addHeader(std::move(head));
        feed_->onOpen = [this](const youtube::Video& video, std::size_t index) { openAt(video, index); };
        feed_->onPage = [this](const youtube::VideoPage&) { describe(); };
        feed_->menuExtras = [this](std::vector<MenuItem>& items, const youtube::Video& video) {
            playlistItems(session_, list_, video, items, [this, life = token_, id = video.id] {
                if (!life.cancelled()) {
                    feed_->remove(id);
                }
            });
        };
        fetch();
    }

private:
    void fetch() {
        AppSession* session = &session_;
        const std::string id = list_.id;
        feed_->load(
            [session, id](const core::CancelToken& cancel) {
                if (!session->account().signedIn()) {
                    return session->youtube().playlist(id, {}, cancel);
                }
                return session->signedIn<youtube::VideoPage>([&](const std::string& token) { return session->youtube().playlist(id, token, cancel); }, cancel);
            },
            [session](const std::string& token, const core::CancelToken& cancel) {
                if (!session->account().signedIn()) {
                    return session->youtube().feedMore(token, {}, cancel);
                }
                return session->signedIn<youtube::VideoPage>([&](const std::string& access) { return session->youtube().feedMore(token, access, cancel); }, cancel);
            });
        describe();
    }

    void describe() {
        std::string line = core::withoutEmoji(list_.channelName);
        const std::string count = !list_.videoCountText.empty()  ? list_.videoCountText
                                  : feed_->videos().empty() ? std::string()
                                                            : std::to_string(feed_->videos().size()) + " videos loaded";
        if (!count.empty()) {
            line += (line.empty() ? "" : " \xC2\xB7 ") + count;
        }
        details_->setText(line);
        if (list_.thumbnail.empty() && !feed_->videos().empty()) {
            cover_->visible = true;
            cover_->setUrl("https://i.ytimg.com/vi/" + feed_->videos().front().id + "/hq720.jpg", feed_->videos().front().thumbnail);
        }
        feed_->reload();
    }

    void openAt(const youtube::Video& video, std::size_t index) {
        play(session_, video, std::make_shared<const std::vector<youtube::Video>>(feed_->videos()), index);
    }

    void start(bool mixed) {
        std::vector<youtube::Video> videos = feed_->videos();
        if (videos.empty()) {
            return;
        }
        if (mixed) {
            shuffle(videos);
        }
        const youtube::Video first = videos.front();
        play(session_, first, std::make_shared<const std::vector<youtube::Video>>(std::move(videos)), 0);
    }

    void menu() {
        std::vector<MenuItem> items;
        playlistMenu(session_, list_, items, [this, life = token_](const std::string& title) {
            if (life.cancelled()) {
                return;
            }
            list_.title = title;
            name_->setText(core::withoutEmoji(title));
        });
        items.push_back({"open_in_new", "Open in browser", [id = list_.id] { openInBrowser("https://www.youtube.com/playlist?list=" + id); }});
        openMenu(list_.title, std::move(items));
    }

    youtube::Video list_;
    ui::ImageView* cover_;
    ui::Label* name_;
    ui::Label* details_;
    Feed* feed_;
};

const char* const kKinds[] = {"All", "Videos", "Shorts", "Channels", "Playlists", "Live"};

}  // namespace

SearchPage* SearchPage::current() { return gSearch; }

SearchPage::SearchPage(AppSession& session, const std::string& query) : ShellScreen(session) {
    gSearch = this;
    background = ui::theme().background;
    hidesHints = true;
    enterRise = 0;
    column_ = add<ui::Box>(ui::Axis::Column);
    column_->width = ui::SizeSpec::fill();
    column_->height = ui::SizeSpec::fill();
    bar_ = column_->add<ui::Box>(ui::Axis::Row);
    bar_->width = ui::SizeSpec::fill();
    bar_->height = ui::SizeSpec::fixed(kBarHeight);
    bar_->crossAlign = ui::CrossAlign::Center;
    bar_->gap = 8;
    bar_->add<IconTap>("arrow_back", [] {
        if (ui::Application* app = ui::Application::current()) {
            app->backPressed();
        }
    }, 42.0f, 76.0f);
    auto* field = bar_->add<Tap>([this] { edit(); });
    field->width = ui::SizeSpec::fill();
    field->height = ui::SizeSpec::fixed(64);
    field->background = faint();
    field->cornerRadius = 32;
    field->padding = {0, 24, 0, 24};
    field_ = field->add<ui::Label>("Search YouTube", text(25));
    field_->width = ui::SizeSpec::fill();
    bar_->add<IconTap>("mic", [] { bridge::send("voice"); }, 40.0f, 72.0f);
    bar_->add<IconTap>("tune", [this] { openFilters(); }, 40.0f, 72.0f);
    suggestions_ = column_->add<ui::VScroll>();
    suggestions_->width = ui::SizeSpec::fill();
    suggestions_->height = ui::SizeSpec::fill();
    auto rows = std::make_unique<ui::Box>(ui::Axis::Column);
    rows->width = ui::SizeSpec::fill();
    rows->padding.bottom = 700;
    suggestionRows_ = rows.get();
    suggestions_->setContent(std::move(rows));
    feed_ = column_->add<Feed>(*this, Feed::Look::Cards);
    feed_->canRefresh = false;
    feed_->visible = false;
    auto chips = std::make_unique<HScroll>();
    chips->margin = {4, 0, 14, 0};
    chips_ = chips.get();
    for (std::size_t i = 0; i < 6; ++i) {
        chips_->row()->add<Chip>(kKinds[i], [this, i] {
            using Type = youtube::SearchFilters::Type;
            const Type types[] = {Type::Any, Type::Video, Type::Short, Type::Channel, Type::Playlist, Type::Any};
            filters_.type = types[i];
            filters_.live = i == 5;
            refreshChips();
            fetch();
        });
    }
    feed_->addHeader(std::move(chips));
    auto correction = std::make_unique<Tap>();
    correction_ = correction.get();
    correction_->visible = false;
    correction_->width = ui::SizeSpec::fill();
    correction_->padding = {4, kSide, 20, kSide};
    correctionText_ = correction_->add<ui::Label>("", text(23));
    correctionText_->maxLines = 3;
    correctionText_->width = ui::SizeSpec::fill();
    feed_->addHeader(std::move(correction));
    refreshChips();
    bind(platform::Action::Back, "", [this] {
        if (editing_ && searched_) {
            cancelled();
            return true;
        }
        return false;
    });
    if (!query.empty()) {
        search(query);
    }
}

SearchPage::~SearchPage() {
    if (gSearch == this) {
        gSearch = nullptr;
    }
    bridge::send("editclose");
}

void SearchPage::onShow() {
    gSearch = this;
    if (query_.empty() && !editing_) {
        later([this] { edit(); });
    }
}

void SearchPage::onHide() {
    if (editing_) {
        editing_ = false;
        bridge::send("editclose");
    }
}

void SearchPage::layout(ui::TextMetrics& metrics) {
    const ui::Insets safe = ui::viewport().safe;
    column_->padding = {safe.top, 0, 0, 0};
    bar_->padding = {0, safe.right + 8, 0, safe.left + 6};
    ui::Stack::layout(metrics);
}

void SearchPage::edit() {
    editing_ = true;
    typed_ = query_;
    offered_.clear();
    showSuggestions();
    bridge::send("edit", query_, "Search YouTube", static_cast<double>(kBarHeight * ui::viewport().scale));
}

void SearchPage::typed(const std::string& text) {
    typed_ = text;
    const unsigned generation = ++generation_;
    showSuggestions();
    if (text.empty()) {
        offered_.clear();
        return;
    }
    AppSession* session = &session_;
    const core::CancelToken cancel = token_;
    after(140, [this, session, text, cancel, generation] {
        if (generation != generation_) {
            return;
        }
        run<core::Result<std::vector<std::string>>>([session, text, cancel] { return session->youtube().suggestions(text, cancel); },
                                                    [this, generation](core::Result<std::vector<std::string>> words) {
                                                        if (generation == generation_ && words.ok() && editing_) {
                                                            offered_ = std::move(words.value());
                                                            showSuggestions();
                                                        }
                                                    });
    });
}

void SearchPage::showSuggestions() {
    suggestions_->visible = true;
    feed_->visible = false;
    suggestionRows_->clearChildren();
    const auto row = [this](const std::string& words, bool past) {
        auto* line = suggestionRows_->add<Tap>([this, words] { search(words); });
        line->width = ui::SizeSpec::fill();
        line->padding = {4, 10, 4, kSide + 6};
        line->gap = 24;
        line->add<IconPicture>(past ? "history" : "search", 38.0f, ui::theme().textSecondary);
        auto* label = line->add<ui::Label>(words, text(26));
        label->width = ui::SizeSpec::fill();
        if (past) {
            line->onHold = [this, words] {
                openConfirm("Remove \"" + words + "\"?", {}, "Remove", [this, words] {
                    auto& recent = session_.settings().recentSearches;
                    recent.erase(std::remove(recent.begin(), recent.end(), words), recent.end());
                    session_.saveSettings();
                    showSuggestions();
                });
            };
        }
        line->add<IconTap>("north_west", [this, words] {
            bridge::send("edittext", words + " ");
            typed(words + " ");
        }, 34.0f, 72.0f);
    };
    std::size_t shown = 0;
    for (const std::string& term : session_.settings().recentSearches) {
        const bool matches = typed_.empty() || typed_ == query_ || core::withoutEmoji(term).find(typed_) == 0;
        if (matches && (typed_.empty() || ++shown <= 3)) {
            row(term, true);
        }
    }
    for (const std::string& words : offered_) {
        row(words, false);
    }
    markDirty();
}

void SearchPage::submitted(const std::string& text) {
    if (text.empty()) {
        cancelled();
        return;
    }
    search(text);
}

void SearchPage::cancelled() {
    editing_ = false;
    ++generation_;
    bridge::send("editclose");
    if (searched_) {
        suggestions_->visible = false;
        feed_->visible = true;
        field_->setText(query_);
        markDirty();
    }
}

void SearchPage::search(const std::string& query) {
    editing_ = false;
    ++generation_;
    bridge::send("editclose");
    if (const auto id = youtube::videoIdFrom(query); id && query.size() != 11) {
        openLink(session_, query);
        return;
    }
    if (query.size() > 1 && query[0] == '#' && query.find(' ') == std::string::npos) {
        openHashtagPage(session_, query);
        return;
    }
    query_ = query;
    searched_ = true;
    field_->setText(query);
    if (!incognito()) {
        addRecentSearch(session_.settings(), query);
        session_.saveSettings();
    }
    suggestions_->visible = false;
    feed_->visible = true;
    fetch();
}

void SearchPage::fetch() {
    AppSession* session = &session_;
    const std::string query = query_;
    const std::string params = youtube::searchParams(filters_);
    if (query.empty()) {
        return;
    }
    feed_->shorts = true;
    feed_->shelf = filters_.type != youtube::SearchFilters::Type::Short;
    feed_->emptyText = "No results for " + query;
    const unsigned generation = generation_;
    correction_->visible = false;
    feed_->load([this, session, query, params, generation](const core::CancelToken& cancel) {
                    auto page = session->youtube().search(query, cancel, params);
                    if (page.ok()) {
                        auto& items = page.value().items;
                        const auto place = static_cast<std::ptrdiff_t>(std::min<std::size_t>(items.size(), 5));
                        items.insert(items.begin() + place, page.value().mixes.begin(), page.value().mixes.end());
                        if (ui::Application* app = ui::Application::current()) {
                            app->mainQueue().post([this, cancel, generation, shown = page.value()] {
                                if (!cancel.cancelled() && generation == generation_) {
                                    showCorrection(shown);
                                }
                            });
                        }
                    }
                    return page;
                },
                [session](const std::string& token, const core::CancelToken& cancel) { return session->youtube().searchMore(token, cancel); });
    markDirty();
}

void SearchPage::showCorrection(const youtube::VideoPage& page) {
    const bool instead = !page.correctedQuery.empty() && !page.originalQuery.empty();
    const std::string other = instead ? page.originalQuery : page.didYouMean;
    correction_->visible = !other.empty();
    if (other.empty()) {
        return;
    }
    correctionText_->setText(instead ? "Showing results for " + page.correctedQuery + "\nSearch instead for " + other
                                     : "Did you mean " + other + "?");
    correction_->onPress = [this, other, instead, params = page.originalParams] {
        if (!instead) {
            search(other);
            return;
        }
        AppSession* session = &session_;
        correction_->visible = false;
        feed_->load([session, other, params](const core::CancelToken& cancel) { return session->youtube().search(other, cancel, params); },
                    [session](const std::string& token, const core::CancelToken& cancel) { return session->youtube().searchMore(token, cancel); });
    };
    feed_->reload();
}

void SearchPage::refreshChips() {
    using Type = youtube::SearchFilters::Type;
    std::size_t index = 0;
    switch (filters_.type) {
    case Type::Video:
        index = 1;
        break;
    case Type::Short:
        index = 2;
        break;
    case Type::Channel:
        index = 3;
        break;
    case Type::Playlist:
        index = 4;
        break;
    case Type::Any:
        index = filters_.live ? 5 : 0;
        break;
    }
    const auto& chips = chips_->row()->children();
    for (std::size_t i = 0; i < chips.size(); ++i) {
        static_cast<Chip*>(chips[i].get())->setSelected(i == index);
    }
}

void SearchPage::openFilters() {
    bridge::send("editclose");
    auto column = std::make_unique<ui::Box>(ui::Axis::Column);
    column->width = ui::SizeSpec::fill();
    column->gap = 14;
    column->padding.bottom = 16;
    auto draft = std::make_shared<youtube::SearchFilters>(filters_);
    const auto group = [&](const std::string& title, const std::vector<std::string>& names, int selected, std::function<void(int)> chosen) {
        auto* label = column->add<ui::Label>(title, text(23, ui::FontWeight::SemiBold));
        label->margin = {8, kSide + 4, 0, kSide + 4};
        auto* row = column->add<HScroll>();
        for (std::size_t i = 0; i < names.size(); ++i) {
            auto* chip = row->row()->add<Chip>(names[i], [row, i, chosen] {
                const auto& chips = row->row()->children();
                for (std::size_t c = 0; c < chips.size(); ++c) {
                    static_cast<Chip*>(chips[c].get())->setSelected(c == i);
                }
                chosen(static_cast<int>(i));
            });
            chip->setSelected(static_cast<int>(i) == selected);
        }
    };
    using Filters = youtube::SearchFilters;
    group("Sort by", {"Relevance", "Upload date", "View count", "Rating"}, static_cast<int>(draft->sort), [draft](int i) { draft->sort = static_cast<Filters::Sort>(i); });
    group("Upload date", {"Any time", "Last hour", "Today", "This week", "This month", "This year"}, static_cast<int>(draft->upload), [draft](int i) { draft->upload = static_cast<Filters::Upload>(i); });
    group("Type", {"All", "Video", "Channel", "Playlist", "Short"}, static_cast<int>(draft->type), [draft](int i) { draft->type = static_cast<Filters::Type>(i); });
    group("Duration", {"Any", "Under 4 minutes", "4 - 20 minutes", "Over 20 minutes"}, static_cast<int>(draft->length), [draft](int i) { draft->length = static_cast<Filters::Length>(i); });
    group("Live", {"Any", "Live now"}, draft->live ? 1 : 0, [draft](int i) { draft->live = i == 1; });
    auto* buttons = column->add<ui::Box>(ui::Axis::Row);
    buttons->gap = 14;
    buttons->margin = {18, kSide + 4, 0, kSide + 4};
    auto* apply = buttons->add<Chip>("Apply", [this, draft] {
        filters_ = *draft;
        closeSheet();
        refreshChips();
        if (searched_) {
            suggestions_->visible = false;
            feed_->visible = true;
        }
        fetch();
    });
    apply->setSelected(true);
    buttons->add<Chip>("Reset", [this] {
        filters_ = {};
        closeSheet();
        refreshChips();
        fetch();
    });
    openSheet("Search filters", std::move(column), 0.85f);
}

void openPostComments(AppSession& session, const std::string& params) {
    if (params.empty()) {
        toast("Comments are turned off");
        return;
    }
    AppSession* shared = &session;
    background<core::Result<youtube::PostDetail>>([shared, params] { return shared->youtube().postDetail(params); },
                                                  [shared](core::Result<youtube::PostDetail> detail) {
                                                      if (!detail.ok()) {
                                                          toast(errorText(detail.error()));
                                                      } else if (detail.value().commentsContinuation.empty()) {
                                                          toast("No comments");
                                                      } else {
                                                          CommentSource source;
                                                          source.first = detail.value().commentsContinuation;
                                                          source.post = true;
                                                          openSheet("Comments", makeCommentsPanel(*shared, std::move(source), {}), 0.86f);
                                                      }
                                                  });
}

void openChannelPage(AppSession& session, const std::string& channelId, const std::string& name) {
    if (ui::Application* app = ui::Application::current(); app != nullptr && !channelId.empty()) {
        minimizePlayer();
        app->push(std::make_unique<ChannelPage>(session, channelId, name));
    }
}

void openPlaylistPage(AppSession& session, const youtube::Video& playlist) {
    if (ui::Application* app = ui::Application::current(); app != nullptr && !playlist.id.empty()) {
        minimizePlayer();
        app->push(std::make_unique<PlaylistPage>(session, playlist));
    }
}

void openSearchPage(AppSession& session, const std::string& query) {
    if (ui::Application* app = ui::Application::current()) {
        minimizePlayer();
        app->push(std::make_unique<SearchPage>(session, query));
    }
}

void openFeedPage(AppSession& session, const std::string& title, const std::string& browseId) {
    if (ui::Application* app = ui::Application::current()) {
        auto page = std::make_unique<FeedPage>(session, title, Feed::Look::Rows);
        page->feed().load(signedInFeed(session, browseId.c_str()), signedInFeedMore(session));
        app->push(std::move(page));
    }
}

}  // namespace playtube::app::phone
