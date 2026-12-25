#include <algorithm>
#include <memory>
#include <utility>

#include "app/phone/cards.hpp"
#include "app/phone/feed.hpp"
#include "app/phone/phone.hpp"
#include "app/phone/watch.hpp"
#include "app/shell/chrome.hpp"
#include "app/shell/video_pages.hpp"
#include "core/log.hpp"
#include "core/utf.hpp"

namespace playtube::app::phone {

namespace {

using Done = core::Result<core::Unit>;

void act(AppSession& session, std::function<Done(const std::string& token)> call, const std::string& said,
         std::function<void()> after = {}) {
    account<core::Unit>(session, std::move(call), [said, after = std::move(after)](Done done) {
        if (!done.ok()) {
            PF_LOG_WARN("account: %s", done.error().message.c_str());
            toast(errorText(done.error()));
            return;
        }
        if (!said.empty()) {
            toast(said);
        }
        if (after) {
            after();
        }
    });
}

void tell(AppSession& session, const youtube::Video& video, bool channel) {
    AppSession* shared = &session;
    account<youtube::FeedbackReply>(
        session,
        [shared, video, channel](const std::string& token) -> core::Result<youtube::FeedbackReply> {
            std::string wanted = channel ? video.feedbackDontRecommend : video.feedbackNotInterested;
            if (wanted.empty()) {
                auto menu = shared->youtube().tileMenu(video, token);
                if (!menu.ok()) {
                    return menu.error();
                }
                wanted = channel ? menu.value().dontRecommend : menu.value().notInterested;
            }
            if (wanted.empty()) {
                return core::makeError(core::ErrorKind::NotFound, "YouTube offers no such choice for this video");
            }
            return shared->youtube().sendFeedback(wanted, token);
        },
        [channel](core::Result<youtube::FeedbackReply> reply) {
            if (!reply.ok()) {
                toast(errorText(reply.error()));
                return;
            }
            toast(!reply.value().processed ? "YouTube did not accept that" : channel ? "Channel will not be recommended" : "You will see less of this");
        });
}

void createPlaylist(AppSession& session, const std::string& videoId) {
    AppSession* shared = &session;
    askText("New playlist", {}, "Name", [shared, videoId](const std::string& name) {
        if (name.empty()) {
            return;
        }
        openChoice("Who can see it", {"Private", "Unlisted", "Public"}, 0, [shared, videoId, name](int index) {
            const youtube::Privacy privacy = index == 2 ? youtube::Privacy::Public : index == 1 ? youtube::Privacy::Unlisted : youtube::Privacy::Private;
            account<std::string>(*shared, [shared, videoId, name, privacy](const std::string& token) { return shared->youtube().createPlaylist(name, privacy, videoId, token); },
                                 [shared, name](core::Result<std::string> made) {
                                     shared->dropKept("library/");
                                     toast(made.ok() ? "Created " + name : errorText(made.error()));
                                 });
        });
    });
}

class NoticeRow : public Tap {
public:
    explicit NoticeRow(const youtube::Notification& notice) {
        width = ui::SizeSpec::fill();
        padding = {16, kSide, 16, kSide};
        gap = 18;
        crossAlign = ui::CrossAlign::Start;
        background = notice.read ? ui::Color{0, 0, 0, 0} : faint();
        auto* avatar = add<Avatar>(60.0f);
        avatar->show(notice.text, notice.avatar);
        auto* texts = add<ui::Box>(ui::Axis::Column);
        texts->width = ui::SizeSpec::fill();
        texts->gap = 5;
        auto* label = texts->add<ui::Label>(core::withoutEmoji(notice.text), text(23));
        label->width = ui::SizeSpec::fill();
        label->maxLines = 3;
        auto* when = texts->add<ui::Label>(notice.sentText, text(19));
        when->color = ui::theme().textSecondary;
        if (!notice.thumbnail.empty()) {
            auto* image = add<ui::ImageView>();
            image->width = ui::SizeSpec::fixed(150);
            image->height = ui::SizeSpec::fixed(84);
            image->cornerRadius = 10;
            image->setUrl(notice.thumbnail);
        }
    }
};

}  // namespace

void feedbackItems(AppSession& session, const youtube::Video& video, std::vector<MenuItem>& items) {
    if (!session.account().signedIn() || video.isChannel || video.playlist) {
        return;
    }
    const bool known = !video.feedbackNotInterested.empty() || !video.feedbackDontRecommend.empty() || !video.menuPanelId.empty();
    if (!known) {
        return;
    }
    AppSession* shared = &session;
    items.push_back({"not_interested", "Not interested", [shared, video] { tell(*shared, video, false); }});
    items.push_back({"do_not_disturb_on", "Don't recommend channel", [shared, video] { tell(*shared, video, true); }});
}

void playlistItems(AppSession& session, const youtube::Video& list, const youtube::Video& video,
                   std::vector<MenuItem>& items, std::function<void()> removed) {
    const bool mine = session.account().signedIn();
    if (!mine) {
        return;
    }
    AppSession* shared = &session;
    items.push_back({"delete", list.id == "LL" ? "Remove from Liked videos" : "Remove from this playlist", [shared, list, video, removed] {
                         if (list.id == "LL") {
                             act(*shared, [shared, id = video.id](const std::string& token) { return shared->youtube().rate(id, youtube::Rating::None, token); }, "Removed", removed);
                             return;
                         }
                         act(*shared, [shared, list, video](const std::string& token) { return shared->youtube().removeFromPlaylist(list.id, video, token); }, "Removed", removed);
                     }});
}

void playlistMenu(AppSession& session, const youtube::Video& list, std::vector<MenuItem>& items,
                  std::function<void(const std::string&)> renamed) {
    if (!session.account().signedIn() || list.id == "LL" || list.id == "WL") {
        return;
    }
    AppSession* shared = &session;
    items.push_back({"bookmark_border", "Save playlist to library", [shared, id = list.id] {
                         act(*shared, [shared, id](const std::string& token) { return shared->youtube().savePlaylist(id, true, token); }, "Playlist saved");
                         shared->dropKept("library/");
                     }});
    items.push_back({"edit", "Rename", [shared, list, renamed] {
                         askText("Rename playlist", list.title, "Name", [shared, id = list.id, renamed](const std::string& name) {
                             if (name.empty()) {
                                 return;
                             }
                             act(*shared, [shared, id, name](const std::string& token) { return shared->youtube().renamePlaylist(id, name, token); }, "Renamed",
                                 [shared, renamed, name] {
                                     shared->dropKept("library/");
                                     renamed(name);
                                 });
                         });
                     }});
    items.push_back({"lock", "Who can see it", [shared, id = list.id] {
                         openChoice("Who can see it", {"Private", "Unlisted", "Public"}, -1, [shared, id](int index) {
                             const youtube::Privacy privacy = index == 2 ? youtube::Privacy::Public : index == 1 ? youtube::Privacy::Unlisted : youtube::Privacy::Private;
                             act(*shared, [shared, id, privacy](const std::string& token) { return shared->youtube().setPlaylistPrivacy(id, privacy, token); }, "Changed");
                         });
                     }});
    items.push_back({"delete", "Delete playlist", [shared, list] {
                         openConfirm("Delete " + core::withoutEmoji(list.title) + "?", "This cannot be undone.", "Delete", [shared, id = list.id] {
                             act(*shared, [shared, id](const std::string& token) { return shared->youtube().deletePlaylist(id, token); }, "Playlist deleted", [shared] {
                                 shared->dropKept("library/");
                                 popToMain();
                             });
                         });
                     }});
}

void historyItems(AppSession& session, const youtube::Video& video, std::vector<MenuItem>& items, std::function<void()> removed) {
    AppSession* shared = &session;
    items.push_back({"delete", "Remove from history", [shared, video, removed] {
                         act(*shared, [shared, video](const std::string& token) { return shared->youtube().removeFromHistory(video, token); }, "Removed from history",
                             [shared, removed] {
                                 shared->dropKept("library/");
                                 removed();
                             });
                     }});
}

void historyMenu(AppSession& session, std::vector<MenuItem>& items, std::function<void()> changed) {
    AppSession* shared = &session;
    items.push_back({"pause", "Pause history on my account", [shared] {
                         act(*shared, [shared](const std::string& token) { return shared->youtube().setHistoryPaused(true, token); }, "Account history paused");
                     }});
    items.push_back({"play_arrow", "Turn on history on my account", [shared] {
                         act(*shared, [shared](const std::string& token) { return shared->youtube().setHistoryPaused(false, token); }, "Account history on");
                     }});
    items.push_back({"delete", "Clear all history on my account", [shared, changed] {
                         openConfirm("Clear all watch history on your YouTube account?", "This cannot be undone.", "Clear", [shared, changed] {
                             act(*shared, [shared](const std::string& token) { return shared->youtube().clearHistory(token); }, "History cleared", changed);
                         });
                     }});
}

void removeFromPlaylist(AppSession& session, const std::string& playlistId, const std::string& videoId,
                        const std::string& setVideoId, const std::string& title, std::function<void()> removed) {
    AppSession* shared = &session;
    youtube::Video video;
    video.id = videoId;
    video.setVideoId = setVideoId;
    act(session, [shared, playlistId, video](const std::string& token) { return shared->youtube().removeFromPlaylist(playlistId, video, token); }, "Removed from " + title,
        [shared, removed] {
            shared->dropKept("library/");
            if (removed) {
                removed();
            }
        });
}

void newPlaylistItem(AppSession& session, const std::string& videoId, std::vector<MenuItem>& items) {
    AppSession* shared = &session;
    items.insert(items.begin(), {"add", "New playlist", [shared, videoId] { createPlaylist(*shared, videoId); }});
}

void chooseBell(AppSession& session, const std::string& channelId) {
    if (!signedInOrAsk(session, "Sign in for notifications")) {
        return;
    }
    AppSession* shared = &session;
    std::vector<MenuItem> items;
    const std::pair<const char*, youtube::BellLevel> levels[] = {
        {"All", youtube::BellLevel::All}, {"Personalized", youtube::BellLevel::Personalized}, {"None", youtube::BellLevel::None}};
    for (const auto& level : levels) {
        const char* icon = level.second == youtube::BellLevel::All ? "notifications_active" : level.second == youtube::BellLevel::None ? "notifications_off" : "notifications_none";
        items.push_back({icon, level.first, [shared, channelId, name = std::string(level.first), which = level.second] {
                             act(*shared, [shared, channelId, which](const std::string& token) { return shared->youtube().setBell(channelId, which, token); }, "Notifications: " + name);
                         }});
    }
    openMenu("Notifications from this channel", std::move(items));
}

void loadNotifications(AppSession& session, ShellScreen& page, Feed& feed) {
    AppSession* shared = &session;
    auto body = std::make_unique<ui::Box>(ui::Axis::Column);
    body->width = ui::SizeSpec::fill();
    ui::Box* rows = body.get();
    feed.addHeader(std::move(body));
    const core::CancelToken cancel = page.cancelToken();
    Feed* list = &feed;
    page.run<core::Result<youtube::NotificationPage>>(
        [shared, cancel] {
            return shared->signedIn<youtube::NotificationPage>([&](const std::string& token) { return shared->youtube().notifications(token, cancel); }, cancel);
        },
        [shared, rows, list](core::Result<youtube::NotificationPage> notices) {
            if (!notices.ok() || notices.value().items.empty()) {
                if (!notices.ok()) {
                    PF_LOG_WARN("notifications: %s", notices.error().message.c_str());
                }
                list->load(kept(*shared, AppSession::kSubscriptionsKey, signedInFeed(*shared, "FEsubscriptions")), signedInFeedMore(*shared));
                return;
            }
            for (const youtube::Notification& notice : notices.value().items) {
                auto* row = rows->add<NoticeRow>(notice);
                row->onPress = [shared, notice] {
                    if (!notice.videoId.empty()) {
                        playId(*shared, notice.videoId);
                    } else if (!notice.channelId.empty()) {
                        openChannelPage(*shared, notice.channelId);
                    }
                };
                if (!notice.hideToken.empty()) {
                    row->onHold = [shared, notice, row, list] {
                        openMenu("", {{"visibility_off", "Hide this notification", [shared, notice, row, list] {
                                           row->visible = false;
                                           list->reload();
                                           act(*shared, [shared, notice](const std::string& token) { return shared->youtube().hideNotification(notice, token); }, "Hidden");
                                       }}});
                    };
                }
            }
            list->emptyText.clear();
            list->reload();
        });
    feed.emptyText.clear();
}

}  // namespace playtube::app::phone
