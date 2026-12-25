#include <algorithm>
#include <cstdio>
#include <memory>
#include <set>
#include <utility>

#include "app/phone/cards.hpp"
#include "app/phone/feed.hpp"
#include "app/phone/phone.hpp"
#include "app/phone/playback.hpp"
#include "app/phone/watch.hpp"
#include "app/shell/cards.hpp"
#include "app/shell/chrome.hpp"
#include "app/shell/local_feed.hpp"
#include "app/shell/video_pages.hpp"
#include "core/file_io.hpp"
#include "core/log.hpp"
#include "core/utf.hpp"
#include "platform/android/bridge.hpp"
#include "ui/widgets.hpp"
#include "youtube/feed.hpp"

namespace playtube::app::phone {

namespace bridge = platform::bridge;

namespace {

class HistoryPage : public Page {
public:
    explicit HistoryPage(AppSession& session) : Page(session, "History") {
        addBarIcon("search", [this] {
            askText("Search history", query_, "Search history", [this](const std::string& words) {
                query_ = words;
                show();
            });
        });
        addBarIcon("more_vert", [this] { menu(); });
        feed_ = column_->add<Feed>(*this, Feed::Look::Rows);
        feed_->shelf = false;
        feed_->emptyText = "Nothing watched yet.";
        feed_->menuExtras = [this](std::vector<MenuItem>& items, const youtube::Video& video) { extras(items, video); };
        show();
    }

private:
    void show() {
        const std::string words = core::withoutEmoji(query_);
        setTitle(words.empty() ? "History" : "History: " + words);
        if (session_.account().signedIn()) {
            feed_->load(signedInFeed(session_, "FEhistory"), signedInFeedMore(session_));
        } else {
            youtube::VideoPage page;
            for (const LocalWatch& watch : session_.library().watched()) {
                page.items.push_back(watch.video);
            }
            feed_->show(std::move(page));
        }
        if (words.empty()) {
            feed_->filter({});
        } else {
            feed_->filter([words](const youtube::Video& video) {
                Download probe;
                probe.title = video.title;
                probe.channelName = video.channelName;
                return matchesSearch(probe, words);
            });
        }
    }

    void extras(std::vector<MenuItem>& items, const youtube::Video& video) {
        if (!session_.account().signedIn()) {
            items.push_back({"delete", "Remove from history", [this, id = video.id] {
                                 session_.library().forgetWatched(id);
                                 session_.library().save();
                                 feed_->remove(id);
                             }});
        } else {
            historyItems(session_, video, items, [this, life = token_, id = video.id] {
                if (!life.cancelled()) {
                    feed_->remove(id);
                }
            });
        }
    }

    void menu() {
        std::vector<MenuItem> items;
        Settings& settings = session_.settings();
        const bool signedIn = session_.account().signedIn();
        bool& kept = signedIn ? settings.watchHistory : settings.localHistory;
        items.push_back({kept ? "pause" : "play_arrow", kept ? "Pause history" : "Turn on history", [this, &kept] {
                             kept = !kept;
                             session_.saveSettings();
                             toast(kept ? "History is on" : "History is paused");
                         }});
        if (!signedIn) {
            items.push_back({"delete", "Clear all history", [this] {
                                 openConfirm("Clear all history?", {}, "Clear", [this] {
                                     session_.library().clearWatched();
                                     session_.library().save();
                                     show();
                                 });
                             }});
        } else {
            historyMenu(session_, items, [this, life = token_] {
                if (life.cancelled()) {
                    return;
                }
                session_.dropKept("library/");
                show();
            });
        }
        openMenu("History", std::move(items));
    }

    Feed* feed_;
    std::string query_;
};

class DownloadsPage : public Page {
public:
    explicit DownloadsPage(AppSession& session) : Page(session, "Downloads") {
        addBarIcon("search", [this] {
            askText("Search downloads", query_, "Search downloads", [this](const std::string& words) {
                query_ = words;
                refresh(true);
            });
        });
        feed_ = column_->add<Feed>(*this, Feed::Look::Rows);
        feed_->canRefresh = false;
        feed_->shelf = false;
        feed_->emptyText = "Downloaded videos play without a connection.";
        auto head = std::make_unique<ui::Box>(ui::Axis::Column);
        head->width = ui::SizeSpec::fill();
        head->padding = {4, kSide, 16, kSide};
        room_ = head->add<ui::Label>("", text(kMetaSize));
        room_->color = ui::theme().textSecondary;
        feed_->addHeader(std::move(head));
        feed_->note = [this](const youtube::Video& video) { return state(video.id); };
        feed_->onOpen = [this](const youtube::Video& video, std::size_t) { open(video); };
        feed_->menuExtras = [this](std::vector<MenuItem>& items, const youtube::Video& video) { extras(items, video); };
        refresh(true);
        tick();
    }

private:
    static std::string size(long long bytes) {
        char line[40];
        const double mb = static_cast<double>(bytes) / (1024 * 1024);
        std::snprintf(line, sizeof(line), mb >= 1024 ? "%.1f GB" : "%.0f MB", mb >= 1024 ? mb / 1024 : mb);
        return line;
    }

    std::string state(const std::string& id) const {
        const auto d = session_.downloads().find(id);
        if (!d) {
            return {};
        }
        const std::string high = d->height > 0 ? std::to_string(d->height) + "p \xC2\xB7 " : std::string();
        switch (d->state) {
        case DownloadState::Done:
            return high + size(d->bytes);
        case DownloadState::Queued:
            return "Waiting";
        case DownloadState::Paused:
            return "Paused at " + std::to_string(d->percent()) + "%";
        case DownloadState::Failed:
            return "Failed. Tap to try again.";
        case DownloadState::Downloading:
            break;
        }
        return std::to_string(d->percent()) + "% \xC2\xB7 " + size(static_cast<long long>(d->bytesPerSecond)) + "/s";
    }

    void refresh(bool whole) {
        generation_ = session_.downloads().generation();
        long long used = 0;
        youtube::VideoPage page;
        std::string shape;
        for (const Download& d : session_.downloads().list()) {
            used += d.bytes;
            if (!matchesSearch(d, query_)) {
                continue;
            }
            youtube::Video video;
            video.id = d.videoId;
            video.title = d.title;
            video.channelName = d.channelName;
            video.channelId = d.channelId;
            video.durationText = d.durationText;
            video.durationSeconds = d.durationSeconds;
            const auto files = session_.downloads().files(d.videoId);
            video.thumbnail = "https://i.ytimg.com/vi/" + d.videoId + "/hqdefault.jpg";
            shape += d.videoId;
            page.items.push_back(std::move(video));
        }
        const long long free = core::freeBytes(session_.downloads().folder());
        room_->setText(size(used) + " used" + (free > 0 ? " \xC2\xB7 " + size(free) + " free" : ""));
        if (whole || shape != shape_) {
            shape_ = shape;
            feed_->show(std::move(page));
        } else {
            feed_->reload();
        }
    }

    void tick() {
        after(900, [this] {
            if (session_.downloads().generation() != generation_) {
                refresh(false);
            }
            tick();
        });
    }

    void open(const youtube::Video& video) {
        const auto d = session_.downloads().find(video.id);
        if (!d) {
            return;
        }
        if (d->state == DownloadState::Paused || d->state == DownloadState::Failed) {
            session_.downloads().resume(video.id);
            return;
        }
        if (d->state != DownloadState::Done) {
            session_.downloads().pause(video.id);
            return;
        }
        auto queue = std::make_shared<std::vector<youtube::Video>>();
        std::size_t index = 0;
        for (const youtube::Video& other : feed_->videos()) {
            const auto one = session_.downloads().find(other.id);
            if (one && one->state == DownloadState::Done) {
                if (other.id == video.id) {
                    index = queue->size();
                }
                queue->push_back(other);
            }
        }
        play(session_, video, queue, index);
    }

    void extras(std::vector<MenuItem>& items, const youtube::Video& video) {
        const auto d = session_.downloads().find(video.id);
        if (!d) {
            return;
        }
        if (d->state == DownloadState::Downloading || d->state == DownloadState::Queued) {
            items.push_back({"pause", "Pause download", [this, id = video.id] { session_.downloads().pause(id); }});
        } else if (d->state != DownloadState::Done) {
            items.push_back({"play_arrow", "Resume download", [this, id = video.id] { session_.downloads().resume(id); }});
        }
        items.push_back({"delete", "Delete download", [this, id = video.id] {
                             openConfirm("Delete this download?", {}, "Delete", [this, id] {
                                 session_.downloads().remove(id);
                                 refresh(true);
                             });
                         }});
    }

    Feed* feed_;
    ui::Label* room_;
    std::string query_;
    std::string shape_;
    unsigned generation_ = 0;
};

class NotificationsPage : public Page {
public:
    explicit NotificationsPage(AppSession& session) : Page(session, "Notifications") {
        feed_ = column_->add<Feed>(*this, Feed::Look::Rows);
        feed_->shelf = false;
        feed_->emptyText = "No new videos from your subscriptions.";
        const std::set<std::string> fresh = session.news().visitSubscriptions();
        (void)fresh;
        if (session_.account().signedIn()) {
            loadNotifications(session_, *this, *feed_);
        } else if (session_.library().channels().empty()) {
            feed_->message("Subscribe to channels to see their new videos here.");
        } else {
            feed_->load(localSubscriptionsFeed(session_), {});
        }
    }

private:
    Feed* feed_;
};

class SignInPage : public Page {
public:
    explicit SignInPage(AppSession& session) : Page(session, "Sign in") {
        auto* box = column_->add<ui::Box>(ui::Axis::Column);
        box->width = ui::SizeSpec::fill();
        box->padding = {40, 40, 0, 40};
        box->gap = 26;
        steps_ = box->add<ui::Label>("", text(26));
        steps_->maxLines = 0;
        steps_->width = ui::SizeSpec::fill();
        code_ = box->add<ui::Label>("", text(64, ui::FontWeight::Bold));
        auto* buttons = box->add<ui::Box>(ui::Axis::Row);
        buttons->gap = 14;
        open_ = buttons->add<Chip>("Copy code and open", [this] {
            copyText(code_->text());
            openInBrowser(address_.empty() ? "https://www.youtube.com/activate" : address_);
        }, "open_in_new");
        open_->setSelected(true);
        open_->visible = false;
        retry_ = buttons->add<Chip>("Try again", [this] { later([this] { start(); }); });
        retry_->visible = false;
        auto* status = box->add<ui::Box>(ui::Axis::Row);
        status->gap = 18;
        status->width = ui::SizeSpec::fill();
        status->crossAlign = ui::CrossAlign::Center;
        spinner_ = status->add<ui::Spinner>();
        status_ = status->add<ui::Label>("", text(24));
        status_->maxLines = 4;
        status_->width = ui::SizeSpec::fill();
        status_->color = ui::theme().textSecondary;
        start();
    }

private:
    void start() {
        code_->setText({});
        retry_->visible = open_->visible = false;
        spinner_->visible = true;
        status_->setText("Getting a code");
        ++generation_;
        AppSession* shared = &session_;
        const core::CancelToken cancel = token_;
        run<core::Result<youtube::DeviceCode>>([shared, cancel] { return shared->auth().start(cancel); },
                                               [this](core::Result<youtube::DeviceCode> code) { show(code); });
    }

    void show(const core::Result<youtube::DeviceCode>& code) {
        if (!code.ok()) {
            fail(errorText(code.error()));
            return;
        }
        code_->setText(code.value().userCode);
        address_ = code.value().verificationUrl;
        const std::size_t plain = address_.find("://");
        steps_->setText("Open " + (plain == std::string::npos ? address_ : address_.substr(plain + 3)) + " and enter this code.");
        open_->visible = true;
        status_->setText("Waiting for you to enter the code");
        device_ = code.value().deviceCode;
        interval_ = static_cast<float>(code.value().interval) * 1000.0f;
        left_ = static_cast<float>(code.value().expiresIn) * 1000.0f;
        schedule();
        markDirty();
    }

    void schedule() {
        const unsigned generation = generation_;
        left_ -= interval_;
        after(interval_, [this, generation] {
            if (generation == generation_) {
                poll();
            }
        });
    }

    void poll() {
        if (left_ <= 0) {
            start();
            return;
        }
        AppSession* shared = &session_;
        const std::string device = device_;
        const core::CancelToken cancel = token_;
        const unsigned generation = generation_;
        run<core::Result<youtube::Token>>(
            [shared, device, cancel] { return shared->auth().poll(device, cancel); },
            [this, generation](core::Result<youtube::Token> token) {
                if (generation != generation_) {
                    return;
                }
                if (!token.ok()) {
                    if (token.error().kind == core::ErrorKind::Unauthorized) {
                        start();
                    } else {
                        PF_LOG_WARN("sign-in: %s, asked again", token.error().message.c_str());
                        schedule();
                    }
                    return;
                }
                if (token.value().pending) {
                    interval_ += token.value().slowDown ? 5000 : 0;
                    schedule();
                    return;
                }
                done(token.value());
            });
    }

    void done(const youtube::Token& token) {
        status_->setText("Signed in");
        session_.account().signIn(token, {}, session_.now());
        session_.dropKept();
        PF_LOG_INFO("sign-in: done");
        AppSession* shared = &session_;
        const std::string access = token.accessToken;
        phone::background<bool>(
            [shared, access] {
                const auto name = shared->youtube().accountName(access);
                if (name.ok()) {
                    shared->account().setName(name.value());
                }
                return name.ok();
            },
            [shared](bool) {
                if (ui::Application* app = ui::Application::current()) {
                    app->mainQueue().post([shared] {
                        popToMain();
                        reloadMain(*shared);
                        toast("Signed in");
                    });
                }
            });
    }

    void fail(const std::string& words) {
        spinner_->visible = false;
        status_->setText(words);
        retry_->visible = true;
        markDirty();
    }

    ui::Label* steps_;
    ui::Label* code_;
    Chip* open_;
    Chip* retry_;
    ui::Spinner* spinner_;
    ui::Label* status_;
    std::string address_;
    std::string device_;
    float interval_ = 5000;
    float left_ = 0;
    unsigned generation_ = 0;
};

}  // namespace

void openHistoryPage(AppSession& session) {
    if (ui::Application* app = ui::Application::current()) {
        app->push(std::make_unique<HistoryPage>(session));
    }
}

void openDownloadsPage(AppSession& session) {
    if (ui::Application* app = ui::Application::current()) {
        app->push(std::make_unique<DownloadsPage>(session));
    }
}

void openNotificationsPage(AppSession& session) {
    if (ui::Application* app = ui::Application::current()) {
        app->push(std::make_unique<NotificationsPage>(session));
    }
}

void openSignInPage(AppSession& session) {
    if (ui::Application* app = ui::Application::current()) {
        app->push(std::make_unique<SignInPage>(session));
    }
}

void signOut(AppSession& session) {
    AppSession* shared = &session;
    const std::string token = session.account().forget();
    session.dropKept();
#ifndef PLAYTUBE_DEV
    session.submit([shared, token] { shared->auth().revoke(token); });
#endif
    if (ui::Application* app = ui::Application::current()) {
        app->mainQueue().post([shared] {
            popToMain();
            reloadMain(*shared);
            toast("Signed out");
        });
    }
}

void openPlaylistsPage(AppSession& session) {
    ui::Application* app = ui::Application::current();
    if (app == nullptr) {
        return;
    }
    openFeedPage(session, "Playlists", "FEplaylist_aggregation");
}

void showPlaylistChoices(AppSession& session, const std::string& videoId, std::vector<youtube::PlaylistChoice> choices) {
    AppSession* shared = &session;
    std::vector<MenuItem> items;
    for (const youtube::PlaylistChoice& choice : choices) {
        const std::string title = core::withoutEmoji(choice.title);
        MenuItem item;
        item.icon = choice.id == "WL" ? "watch_later" : "playlist_play";
        item.title = title;
        item.checked = choice.contains;
        item.action = [shared, videoId, choice, title] {
            if (choice.contains) {
                removeFromPlaylist(*shared, choice.id, videoId, {}, title, {});
                return;
            }
            account<core::Unit>(*shared, [shared, videoId, id = choice.id](const std::string& token) { return shared->youtube().addToPlaylist(id, videoId, token); },
                                [shared, title](core::Result<core::Unit> done) {
                                    shared->dropKept("library/");
                                    toast(done.ok() ? "Saved to " + title : errorText(done.error()));
                                });
        };
        items.push_back(std::move(item));
    }
    newPlaylistItem(session, videoId, items);
    openMenu("Save to", std::move(items));
}

}  // namespace playtube::app::phone
