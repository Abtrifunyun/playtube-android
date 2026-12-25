#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

#include "app/phone/cards.hpp"
#include "app/phone/feed.hpp"
#include "app/phone/phone.hpp"
#include "app/phone/sections.hpp"
#include "app/shell/cards.hpp"
#include "app/shell/chrome.hpp"
#include "core/log.hpp"
#include "core/utf.hpp"
#include "youtube/search_filters.hpp"

namespace playtube::app::phone {

namespace {

using youtube::ExploreTopic;
using PageResult = core::Result<youtube::ExplorePage>;
using VideoResult = core::Result<youtube::VideoPage>;

struct Topic {
    const char* icon;
    const char* name;
    std::optional<ExploreTopic> topic;
    const char* query;
};

const Topic kTopics[] = {{"trending_up", "Trending", std::nullopt, "trending"},
                         {"music_note", "Music", ExploreTopic::Music, ""},
                         {"videogame_asset", "Gaming", ExploreTopic::Gaming, ""},
                         {"article", "News", ExploreTopic::News, ""},
                         {"sports_soccer", "Sports", ExploreTopic::Sports, ""},
                         {"live_tv", "Live", ExploreTopic::Live, ""},
                         {"school", "Learning", ExploreTopic::Learning, ""},
                         {"style", "Fashion & Beauty", ExploreTopic::Fashion, ""},
                         {"bookmarks", "Courses", ExploreTopic::Courses, ""},
                         {"headphones", "Podcasts", std::nullopt, "podcast full episode"},
                         {"local_movies", "Movies", std::nullopt, "official movie trailer"},
                         {"restaurant", "Food", std::nullopt, "cooking"}};

class SectionsPage : public Page {
public:
    using Load = std::function<PageResult(const core::CancelToken&)>;

    SectionsPage(AppSession& session, const std::string& title, Load load) : Page(session, title), load_(std::move(load)) {
        addBarIcon("search", [this] { openSearchPage(session_); });
        feed_ = column_->add<Feed>(*this, Feed::Look::Cards);
        auto head = std::make_unique<ui::Box>(ui::Axis::Column);
        head->width = ui::SizeSpec::fill();
        body_ = head.get();
        feed_->addHeader(std::move(head));
        fetch(load_, true);
    }

private:
    void fetch(const Load& load, bool tabs) {
        const unsigned generation = ++generation_;
        feed_->load(
            [this, load, tabs, generation](const core::CancelToken& cancel) -> VideoResult {
                auto page = load(cancel);
                if (!page.ok()) {
                    return page.error();
                }
                youtube::VideoPage loose;
                if (page.value().sections.size() == 1 && page.value().sections.front().items.size() > 14) {
                    loose.items = std::move(page.value().sections.front().items);
                    page.value().sections.clear();
                    keepVideos(loose.items);
                }
                if (ui::Application* app = ui::Application::current()) {
                    app->mainQueue().post([this, cancel, tabs, generation, shown = std::move(page.value())] {
                        if (!cancel.cancelled() && generation == generation_) {
                            show(shown, tabs);
                        }
                    });
                }
                return loose;
            },
            {});
        feed_->emptyText.clear();
    }

    void show(const youtube::ExplorePage& page, bool tabs) {
        if (tabs) {
            body_->clearChildren();
            if (page.tabs.size() > 1) {
                auto* row = body_->add<HScroll>();
                row->margin.bottom = 16;
                for (std::size_t i = 0; i < page.tabs.size(); ++i) {
                    auto* chip = row->row()->add<Chip>(page.tabs[i].title, [this, row, i, tab = page.tabs[i]] {
                        const auto& chips = row->row()->children();
                        for (std::size_t c = 0; c < chips.size(); ++c) {
                            static_cast<Chip*>(chips[c].get())->setSelected(c == i);
                        }
                        AppSession* session = &session_;
                        fetch([session, tab](const core::CancelToken& cancel) { return session->youtube().explorePage(tab.browseId, tab.params, cancel); }, false);
                    });
                    chip->setSelected(page.tabs[i].selected || (i == 0));
                }
            }
            rows_ = body_->add<ui::Box>(ui::Axis::Column);
            rows_->width = ui::SizeSpec::fill();
        }
        rows_->clearChildren();
        AppSession* session = &session_;
        for (const youtube::Section& section : page.sections) {
            std::function<void()> all;
            if (!section.browseId.empty()) {
                all = [session, section] { openSectionsPage(*session, section.title, section.browseId, section.params); };
            }
            addSection(session_, *rows_, section, std::move(all));
        }
        feed_->reload();
    }

    Load load_;
    Feed* feed_;
    ui::Box* body_;
    ui::Box* rows_ = nullptr;
    unsigned generation_ = 0;
};

class ListPage : public Page {
public:
    ListPage(AppSession& session, const std::string& title, Feed::First first, Feed::More more) : Page(session, title) {
        addBarIcon("search", [this] { openSearchPage(session_); });
        feed_ = column_->add<Feed>(*this, Feed::Look::Cards);
        feed_->load(std::move(first), std::move(more));
    }

private:
    Feed* feed_;
};

class ExploreHome : public Page {
public:
    explicit ExploreHome(AppSession& session) : Page(session, "Explore") {
        addBarIcon("search", [this] { openSearchPage(session_); });
        auto* scroll = column_->add<ui::VScroll>();
        scroll->width = ui::SizeSpec::fill();
        scroll->height = ui::SizeSpec::fill();
        auto grid = std::make_unique<ui::Box>(ui::Axis::Column);
        grid->width = ui::SizeSpec::fill();
        grid->padding = {10, kSide, 260, kSide};
        grid->gap = 16;
        const int columns = ui::viewport().portrait() ? 2 : 4;
        ui::Box* row = nullptr;
        int at = 0;
        for (const Topic& topic : kTopics) {
            if (at++ % columns == 0) {
                row = grid->add<ui::Box>(ui::Axis::Row);
                row->width = ui::SizeSpec::fill();
                row->gap = 16;
            }
            AppSession* shared = &session_;
            auto* tile = row->add<Tap>([shared, topic] { openExplorePage(*shared, topic.name, "topic"); });
            tile->width = ui::SizeSpec::fill();
            tile->height = ui::SizeSpec::fixed(112);
            tile->background = faint();
            tile->cornerRadius = 20;
            tile->padding = {0, 16, 0, 24};
            tile->gap = 18;
            tile->add<IconPicture>(topic.icon, 46.0f);
            auto* label = tile->add<ui::Label>(topic.name, text(25, ui::FontWeight::SemiBold));
            label->width = ui::SizeSpec::fill();
            label->maxLines = 2;
        }
        scroll->setContent(std::move(grid));
    }
};

}  // namespace

void openMix(AppSession& session, const youtube::Video& mix) {
    AppSession* shared = &session;
    toast("Opening mix");
    background<core::Result<youtube::Mix>>([shared, first = mix.firstVideoId, id = mix.id] { return shared->youtube().mix(first, id); },
                                           [shared](core::Result<youtube::Mix> page) {
                                               if (!page.ok() || page.value().items.empty()) {
                                                   toast(page.ok() ? "This mix is empty" : errorText(page.error()));
                                                   return;
                                               }
                                               const auto queue = std::make_shared<const std::vector<youtube::Video>>(std::move(page.value().items));
                                               const auto at = static_cast<std::size_t>(std::max(0, page.value().currentIndex));
                                               const std::size_t index = std::min(at, queue->size() - 1);
                                               play(*shared, (*queue)[index], queue, index);
                                           });
}

void openRadio(AppSession& session, const youtube::Video& video) {
    youtube::Video mix;
    mix.firstVideoId = video.id;
    openMix(session, mix);
}

void openItem(AppSession& session, const youtube::Video& item) {
    if (item.mix) {
        openMix(session, item);
    } else if (item.playlist) {
        openPlaylistPage(session, item);
    } else if (item.isChannel) {
        const bool game = item.channelName.empty() && item.videoCountText.empty() && item.viewsText.find("subscriber") == std::string::npos;
        if (!game) {
            openChannelPage(session, item.id, item.title);
        } else {
            openSectionsPage(session, item.title, item.id, {});
        }
    } else {
        play(session, item);
    }
}

void addSection(AppSession& session, ui::Box& body, const youtube::Section& section, std::function<void()> all) {
    if (section.items.empty()) {
        return;
    }
    auto* box = body.add<ui::Box>(ui::Axis::Column);
    box->width = ui::SizeSpec::fill();
    box->gap = 12;
    box->margin.bottom = 28;
    AppSession* shared = &session;
    const bool more = static_cast<bool>(all);
    auto* head = box->add<Tap>(std::move(all));
    head->width = ui::SizeSpec::fill();
    head->padding = {8, kSide, 8, kSide};
    auto* label = head->add<ui::Label>(core::withoutEmoji(section.title), text(27, ui::FontWeight::Bold));
    label->width = ui::SizeSpec::fill();
    if (more) {
        head->add<IconPicture>("chevron_right", 38.0f);
    }
    auto* row = box->add<HScroll>();
    row->row()->crossAlign = ui::CrossAlign::Start;
    std::size_t count = 0;
    for (const youtube::Video& item : section.items) {
        if (++count > 14) {
            break;
        }
        if (item.isShort) {
            auto* card = row->row()->add<ShortCard>();
            card->width = ui::SizeSpec::fixed(216);
            card->height = ui::SizeSpec::fixed(384);
            card->show(item);
            auto shorts = std::make_shared<std::vector<youtube::Video>>(section.items);
            card->onPress = [shared, shorts, at = count - 1] { openShortsAt(*shared, shorts, at); };
            card->onMenu = [shared, item] { videoMenu(*shared, item); };
            continue;
        }
        auto* card = row->row()->add<MiniCard>(session, item);
        card->onPress = [shared, item] { openItem(*shared, item); };
    }
}

void openSectionsPage(AppSession& session, const std::string& title, const std::string& browseId, const std::string& params) {
    ui::Application* app = ui::Application::current();
    if (app == nullptr) {
        return;
    }
    if (browseId.rfind("VL", 0) == 0) {
        youtube::Video list;
        list.id = browseId.substr(2);
        list.title = title;
        list.playlist = true;
        openPlaylistPage(session, list);
        return;
    }
    AppSession* shared = &session;
    minimizePlayer();
    app->push(std::make_unique<SectionsPage>(session, title, [shared, browseId, params](const core::CancelToken& cancel) {
        return shared->youtube().explorePage(browseId, params, cancel);
    }));
}

void openHashtagPage(AppSession& session, const std::string& tag) {
    ui::Application* app = ui::Application::current();
    if (app == nullptr) {
        return;
    }
    AppSession* shared = &session;
    minimizePlayer();
    app->push(std::make_unique<ListPage>(
        session, tag,
        [shared, tag](const core::CancelToken& cancel) -> VideoResult {
            auto page = shared->youtube().hashtag(tag, cancel);
            if (!page.ok()) {
                return page.error();
            }
            return std::move(page.value().videos);
        },
        [shared](const std::string& token, const core::CancelToken& cancel) { return shared->youtube().hashtagMore(token, cancel); }));
}

void openExplorePage(AppSession& session, const std::string& title, const std::string& query) {
    ui::Application* app = ui::Application::current();
    if (app == nullptr) {
        return;
    }
    if (query.empty()) {
        app->push(std::make_unique<ExploreHome>(session));
        return;
    }
    AppSession* shared = &session;
    for (const Topic& topic : kTopics) {
        if (title != topic.name) {
            continue;
        }
        if (topic.topic) {
            app->push(std::make_unique<SectionsPage>(session, title, [shared, which = *topic.topic](const core::CancelToken& cancel) {
                return shared->youtube().explore(which, cancel);
            }));
            return;
        }
        youtube::SearchFilters filters;
        filters.type = youtube::SearchFilters::Type::Video;
        filters.upload = youtube::SearchFilters::Upload::Week;
        filters.sort = title == "Trending" ? youtube::SearchFilters::Sort::Views : youtube::SearchFilters::Sort::Relevance;
        const std::string params = youtube::searchParams(filters);
        app->push(std::make_unique<ListPage>(
            session, title,
            [shared, words = std::string(topic.query), params](const core::CancelToken& cancel) { return shared->youtube().search(words, cancel, params); },
            [shared](const std::string& token, const core::CancelToken& cancel) { return shared->youtube().searchMore(token, cancel); }));
        return;
    }
}

}  // namespace playtube::app::phone
