#include <algorithm>
#include <cctype>
#include <random>
#include <utility>

#include "app/phone/phone.hpp"
#include "app/phone/sections.hpp"
#include "app/phone/watch.hpp"
#include "app/shell/cards.hpp"
#include "app/shell/chrome.hpp"
#include "core/log.hpp"
#include "core/utf.hpp"
#include "platform/android/bridge.hpp"
#include "platform/platform.hpp"
#include "youtube/links.hpp"

namespace playtube::app::phone {

namespace bridge = platform::bridge;

namespace {

std::function<void(const std::string&)> gTextDone;

std::string queryValue(const std::string& url, const std::string& key) {
    for (const std::string& start : {"?" + key + "=", "&" + key + "="}) {
        const std::size_t at = url.find(start);
        if (at != std::string::npos) {
            const std::size_t from = at + start.size();
            const std::size_t end = url.find_first_of("&#", from);
            return url.substr(from, end == std::string::npos ? std::string::npos : end - from);
        }
    }
    return {};
}

double linkTime(const std::string& url) {
    std::string value = queryValue(url, "t");
    if (value.empty()) {
        value = queryValue(url, "start");
    }
    double total = 0;
    double part = 0;
    bool any = false;
    for (const char c : value) {
        if (c >= '0' && c <= '9') {
            part = part * 10 + (c - '0');
            any = true;
        } else if (c == 'h') {
            total += part * 3600;
            part = 0;
        } else if (c == 'm') {
            total += part * 60;
            part = 0;
        } else {
            break;
        }
    }
    return any ? total + part : -1;
}

std::string pathPart(const std::string& url, const std::string& marker) {
    const std::size_t at = url.find(marker);
    if (at == std::string::npos) {
        return {};
    }
    const std::size_t from = at + marker.size();
    const std::size_t end = url.find_first_of("/?&#", from);
    return url.substr(from, end == std::string::npos ? std::string::npos : end - from);
}

}  // namespace

const core::CancelToken& forever() {
    static const core::CancelToken token;
    return token;
}

void share(const std::string& text, const std::string& title) { bridge::send("share", text, title); }

void shareVideo(const youtube::Video& video, double at) {
    std::string link = video.playlist ? "https://www.youtube.com/playlist?list=" + video.id
                       : video.isChannel ? "https://www.youtube.com/channel/" + video.id
                                         : "https://youtu.be/" + video.id;
    if (at >= 1) {
        link += "?t=" + std::to_string(static_cast<long long>(at));
    }
    share(link, core::withoutEmoji(video.title));
}

void openInBrowser(const std::string& url) { bridge::send("open", url); }

void copyText(const std::string& value) {
    bridge::send("copy", value);
    toast("Copied");
}

void askText(const std::string& title, const std::string& initial, const std::string& hint,
             std::function<void(const std::string&)> done, bool multiline) {
    gTextDone = std::move(done);
    bridge::send(multiline ? "write" : "prompt", initial, title + "\n" + hint);
}

void textAnswered(const std::string& text, bool accepted) {
    const auto done = std::move(gTextDone);
    gTextDone = nullptr;
    if (accepted && done) {
        done(text);
    }
}

void dropTextBox() {
    gTextDone = nullptr;
    bridge::send("editclose");
}

bool signedInOrAsk(AppSession& session, const std::string& purpose) {
    if (session.account().signedIn()) {
        return true;
    }
    AppSession* shared = &session;
    openMenu(purpose, {{"person", "Sign in", [shared] {
                            minimizePlayer();
                            openSignInPage(*shared);
                        }}});
    return false;
}

void openLink(AppSession& session, const std::string& link) {
    std::string url = link;
    const std::size_t at = url.find("http");
    if (at != std::string::npos && at > 0) {
        url = url.substr(at);
    }
    url = url.substr(0, url.find_first_of(" \n\t"));
    PF_LOG_INFO("link: opened from outside or a description");
    const bool ours = url.find("youtube.com") != std::string::npos || url.find("youtu.be") != std::string::npos ||
                      url.find("youtube-nocookie.com") != std::string::npos;
    if (!ours) {
        if (url.rfind("http", 0) == 0) {
            openInBrowser(url);
        } else if (!link.empty()) {
            openSearchPage(session, link);
        }
        return;
    }
    const std::string list = queryValue(url, "list");
    if (const auto id = youtube::videoIdFrom(url)) {
        if (url.find("/shorts/") != std::string::npos) {
            auto one = std::make_shared<std::vector<youtube::Video>>();
            youtube::Video video;
            video.id = *id;
            video.isShort = true;
            one->push_back(video);
            openShortsAt(session, one, 0);
            return;
        }
        playId(session, *id, linkTime(url));
        return;
    }
    if (!list.empty()) {
        youtube::Video playlist;
        playlist.id = list;
        playlist.title = "Playlist";
        playlist.playlist = true;
        minimizePlayer();
        openPlaylistPage(session, playlist);
        return;
    }
    const std::string channel = pathPart(url, "/channel/");
    if (!channel.empty()) {
        minimizePlayer();
        openChannelPage(session, channel);
        return;
    }
    const std::string handle = pathPart(url, "/@");
    if (!handle.empty()) {
        minimizePlayer();
        openSearchPage(session, "@" + handle);
        return;
    }
    const std::string tag = pathPart(url, "/hashtag/");
    if (!tag.empty()) {
        openHashtagPage(session, "#" + tag);
        return;
    }
    const std::string words = queryValue(url, "search_query");
    if (!words.empty()) {
        std::string plain;
        for (std::size_t i = 0; i < words.size(); ++i) {
            if (words[i] == '+') {
                plain += ' ';
            } else if (words[i] == '%' && i + 2 < words.size()) {
                plain += static_cast<char>(std::strtol(words.substr(i + 1, 2).c_str(), nullptr, 16));
                i += 2;
            } else {
                plain += words[i];
            }
        }
        openSearchPage(session, plain);
        return;
    }
    openInBrowser(url);
}

void shuffle(std::vector<youtube::Video>& videos) {
    static std::mt19937 random{std::random_device{}()};
    std::shuffle(videos.begin(), videos.end(), random);
}

void downloadVideo(AppSession& session, const youtube::Video& video) {
    Downloads& downloads = session.downloads();
    if (const auto d = downloads.find(video.id)) {
        if (d->state == DownloadState::Paused || d->state == DownloadState::Failed) {
            downloads.resume(video.id);
            toast("Download resumed");
        } else {
            toast(d->state == DownloadState::Done ? "Already downloaded" : "Already downloading");
        }
        return;
    }
    if (session.settings().wifiDownloads && bridge::ask("network") == "metered") {
        toast("Waiting for Wi-Fi. Change this in Settings.");
        return;
    }
    Download details;
    details.videoId = video.id;
    details.title = video.title;
    details.channelName = video.channelName;
    details.channelId = video.channelId;
    details.durationSeconds = video.durationSeconds;
    details.durationText = video.durationText;
    toast(downloads.add(details) ? "Download started" : "This video cannot be downloaded");
}

void saveToPlaylist(AppSession& session, const std::string& videoId) {
    if (!signedInOrAsk(session, "Sign in to save to playlists")) {
        return;
    }
    AppSession* shared = &session;
    account<std::vector<youtube::PlaylistChoice>>(
        session, [shared, videoId](const std::string& token) { return shared->youtube().playlistChoices(videoId, token); },
        [shared, videoId](core::Result<std::vector<youtube::PlaylistChoice>> choices) {
            if (!choices.ok()) {
                toast(errorText(choices.error()));
                return;
            }
            showPlaylistChoices(*shared, videoId, std::move(choices.value()));
        });
}

void videoMenu(AppSession& session, const youtube::Video& video, std::vector<MenuItem> first, std::vector<MenuItem> last) {
    AppSession* shared = &session;
    std::vector<MenuItem> items = std::move(first);
    if (!video.playlist && !video.isChannel) {
        if (!video.live) {
            items.push_back({"playlist_play", "Play next in queue", [shared, video] {
                                 auto& queue = shared->watchQueue();
                                 queue.erase(std::remove_if(queue.begin(), queue.end(), [&](const youtube::Video& v) { return v.id == video.id; }), queue.end());
                                 queue.insert(queue.begin(), video);
                                 toast("Plays next");
                                 if (Watch* watch = Watch::current()) {
                                     watch->queueChanged();
                                 }
                             }});
            items.push_back({"queue_music", "Add to end of queue", [shared, video] {
                                 auto& queue = shared->watchQueue();
                                 if (std::none_of(queue.begin(), queue.end(), [&](const youtube::Video& v) { return v.id == video.id; })) {
                                     queue.push_back(video);
                                 }
                                 toast("Added to queue (" + std::to_string(queue.size()) + ")");
                                 if (Watch* watch = Watch::current()) {
                                     watch->queueChanged();
                                 }
                             }});
        }
        if (session.account().signedIn()) {
            items.push_back({"watch_later", "Save to Watch later", [shared, id = video.id] {
                                 account<core::Unit>(*shared, [shared, id](const std::string& token) { return shared->youtube().addToPlaylist("WL", id, token); },
                                                     [shared](core::Result<core::Unit> done) {
                                                         shared->dropKept("library/");
                                                         toast(done.ok() ? "Saved to Watch later" : errorText(done.error()));
                                                     });
                             }});
        }
        if (!video.live) {
            items.push_back({"music_note", "Start a mix from this", [shared, video] { openRadio(*shared, video); }});
        }
        items.push_back({"playlist_add", "Save to playlist", [shared, id = video.id] { saveToPlaylist(*shared, id); }});
        if (!video.live) {
            items.push_back({"file_download", "Download", [shared, video] { downloadVideo(*shared, video); }});
        }
    }
    items.push_back({"share", "Share", [video] { shareVideo(video); }});
    if (!video.channelId.empty()) {
        items.push_back({"account_circle", "Go to channel", [shared, video] {
                             minimizePlayer();
                             openChannelPage(*shared, video.channelId, video.channelName);
                         }});
    }
    feedbackItems(session, video, items);
    for (MenuItem& item : last) {
        items.push_back(std::move(item));
    }
    openMenu(core::withoutEmoji(video.title), std::move(items));
}

}  // namespace playtube::app::phone
