// Development check of the YouTube library against the real services (Linux only): one line per call.
// usage: playtube_yt_check [--old-config ~/.config/Playtube/config.json]   (signed-in feeds with that sign-in)
//                          [--only FEATURE]...   (a few spaced requests: formats, comments, ...)
//                          [--mark-watched VIDEO_ID]   (with --old-config: reports watching it, then reads the history)
// Read only unless --mark-watched: nothing is rated, subscribed or saved (that would change the account).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <chrono>
#include <string>
#include <thread>

#include "net/http.hpp"
#include "youtube/account.hpp"
#include "youtube/auth.hpp"
#include "youtube/client.hpp"
#include "youtube/playback.hpp"
#include "youtube/search_filters.hpp"
#include "youtube/storyboard.hpp"

using namespace playtube;
using namespace playtube::youtube;

namespace {

int failures = 0;

void report(bool ok, const std::string& what, const std::string& detail) {
    std::printf("%s %-12s %s\n", ok ? "ok  " : "FAIL", what.c_str(), detail.c_str());
    failures += ok ? 0 : 1;
}

template <typename T>
bool check(const core::Result<T>& result, const char* what) {
    if (!result.ok()) {
        report(false, what, result.error().message);
    }
    return result.ok();
}

// The first kilobyte of a stream, as the player will ask for it.
std::string probe(const net::HttpClient& http, const std::string& url, const std::string& userAgent) {
    net::HttpRequest request;
    request.url = url;
    request.maxBodyBytes = 64 * 1024;
    request.headers = {{"User-Agent", userAgent}, {"Range", "bytes=0-1023"}};
    const auto response = http.send(request);
    return response.ok() ? "HTTP " + std::to_string(response.value().status) + ", " +
                               std::to_string(response.value().body.size()) + " bytes"
                         : response.error().message;
}

bool fetched(const std::string& probeText) { return probeText.rfind("HTTP 20", 0) == 0; }

void pause() { std::this_thread::sleep_for(std::chrono::milliseconds(3300)); }

bool checkFeature(const std::string& name, const net::HttpClient& http, const Client& client) {
    if (name == "formats") {
        StreamPreference wanted;
        wanted.maxHeight = 2160;
        wanted.codecs = {VideoCodec::Av1, VideoCodec::Vp9, VideoCodec::H264};
        const auto streams = client.streams("LXb3EKWsInQ", wanted);
        if (check(streams, "formats")) {
            const Streams& s = streams.value();
            std::string list;
            for (const Quality& q : s.qualities) {
                list += (list.empty() ? "" : ", ") + q.label + " " + codecName(q.codec);
            }
            pause();
            const std::string video = probe(http, s.video, s.userAgent);
            report(fetched(video) && s.quality && s.quality->height == 2160, "formats",
                   s.client + " " + (s.quality ? s.quality->label + " " + codecName(s.quality->codec) : "?") + ", " +
                       video + ", offered: " + list);
        }
        return true;
    }
    if (name == "comments") {
        const auto next = client.next("dQw4w9WgXcQ");
        if (check(next, "comments")) {
            pause();
            const auto page = client.comments(next.value().commentsNewest);
            if (check(page, "comments")) {
                std::string dates;
                for (std::size_t i = 0; i < page.value().items.size() && i < 3; ++i) {
                    dates += (i > 0 ? ", " : "") + page.value().items[i].publishedText;
                }
                report(!page.value().items.empty() && !next.value().commentsTop.empty(), "comments",
                       next.value().commentsCountText + " in all, newest: " + dates);
            }
        }
        return true;
    }
    if (name == "related") {
        const auto next = client.next("dQw4w9WgXcQ");
        if (check(next, "related")) {
            pause();
            const auto more = client.relatedMore(next.value().relatedContinuation);
            if (check(more, "related")) {
                report(!more.value().items.empty() && !more.value().continuation.empty(), "related",
                       std::to_string(next.value().related.size()) + " then " +
                           std::to_string(more.value().items.size()) + " more");
            }
        }
        return true;
    }
    if (name == "channel") {
        const std::string id = "UCBJycsmduvYEL83R_U4JriQ";
        const auto home = client.channelHome(id);
        if (check(home, "channel home")) {
            const ChannelHome& h = home.value();
            report(!h.sections.empty() && h.channel.verified, "channel home",
                   h.channel.name + ", " + std::to_string(h.sections.size()) + " sections, " +
                       std::to_string(h.tabs.size()) + " tabs");
            pause();
            const auto about = client.channelAbout(h.aboutContinuation);
            if (check(about, "about")) {
                report(!about.value().joinedText.empty() && !about.value().links.empty(), "about",
                       about.value().joinedText + ", " + about.value().viewsText + ", " + about.value().country + ", " +
                           about.value().links.front().url);
            }
        }
        pause();
        const auto videos = client.channel(id);
        if (check(videos, "sorts")) {
            const auto& sorts = videos.value().sorts;
            report(sorts.size() >= 3, "sorts", std::to_string(sorts.size()) + " orders");
            if (sorts.size() >= 3) {
                pause();
                const auto oldest = client.channelMore(sorts[2].token);
                if (check(oldest, "sorts")) {
                    report(!oldest.value().items.empty() && !oldest.value().continuation.empty(), "sorts",
                           sorts[2].label + ": " +
                               (oldest.value().items.empty() ? "none" : oldest.value().items.front().publishedText));
                }
            }
        }
        return true;
    }
    if (name == "posts") {
        const auto posts = client.channelPosts("UCBJycsmduvYEL83R_U4JriQ");
        if (check(posts, "posts")) {
            const auto& items = posts.value().items;
            report(!items.empty() && !posts.value().continuation.empty(), "posts", std::to_string(items.size()));
            if (!items.empty()) {
                pause();
                const auto detail = client.postDetail(items.front().detailParams);
                if (check(detail, "post")) {
                    pause();
                    const auto comments = client.postComments(detail.value().commentsContinuation);
                    if (check(comments, "post")) {
                        report(!comments.value().items.empty(), "post",
                               std::to_string(comments.value().items.size()) + " comments");
                    }
                }
            }
        }
        return true;
    }
    if (name == "explore") {
        const std::pair<ExploreTopic, const char*> topics[] = {{ExploreTopic::Gaming, "gaming"},
                                                               {ExploreTopic::Music, "music"}};
        for (const auto& [topic, label] : topics) {
            const auto page = client.explore(topic);
            if (check(page, label)) {
                std::string titles;
                for (const Section& section : page.value().sections) {
                    titles += section.title + " (" + std::to_string(section.items.size()) + "), ";
                }
                report(page.value().sections.size() >= 2, label, titles);
                if (topic == ExploreTopic::Gaming && page.value().sections.size() >= 2) {
                    pause();
                    const Section& trending = page.value().sections[1];
                    const auto all = client.explorePage(trending.browseId, trending.params);
                    if (check(all, "gaming trending")) {
                        std::size_t videos = 0;
                        for (const Section& section : all.value().sections) {
                            videos += section.items.size();
                        }
                        report(videos > 0, "gaming trending", std::to_string(videos) + " videos");
                    }
                    if (!page.value().sections[0].items.empty()) {
                        pause();
                        const auto game = client.explorePage(page.value().sections[0].items[0].id, {});
                        if (check(game, "game")) {
                            report(!game.value().sections.empty(), "game",
                                   page.value().sections[0].items[0].title + ", " +
                                       std::to_string(game.value().sections.size()) + " sections");
                        }
                    }
                }
            }
            pause();
        }
        return true;
    }
    if (name == "hashtag") {
        const auto page = client.hashtag("#synthwave");
        if (check(page, "hashtag")) {
            pause();
            const auto more = client.hashtagMore(page.value().videos.continuation);
            report(!page.value().videos.items.empty() && more.ok() && !more.value().items.empty(), "hashtag",
                   page.value().title + ", " + page.value().infoText + ", " +
                       std::to_string(page.value().videos.items.size()) + " videos, more " +
                       (more.ok() ? std::to_string(more.value().items.size()) : more.error().message));
        }
        return true;
    }
    if (name == "station") {
        const auto station = client.playlist("RDCLAK5uy_kOeihDkxwRjMxrIyvzrY3K-iUiWeaxZhY", {});
        if (check(station, "station")) {
            report(!station.value().items.empty(), "station", std::to_string(station.value().items.size()) + " songs");
        }
        return true;
    }
    if (name == "mix") {
        const auto mix = client.mix("dQw4w9WgXcQ");
        if (check(mix, "mix")) {
            report(mix.value().items.size() > 10 && mix.value().endless, "mix",
                   mix.value().title + ", " + std::to_string(mix.value().items.size()));
        }
        return true;
    }
    if (name == "searchnotes") {
        const auto page = client.search("minecarft redstone tutroial");
        if (check(page, "search notes")) {
            report(!page.value().correctedQuery.empty(), "search notes",
                   page.value().correctedQuery + " instead of " + page.value().originalQuery);
            pause();
            const auto exact = client.search(page.value().originalQuery, {}, page.value().originalParams);
            if (check(exact, "search notes")) {
                report(!exact.value().items.empty() && exact.value().correctedQuery.empty(), "search notes",
                       std::to_string(exact.value().items.size()) + " for the words as typed");
            }
        }
        return true;
    }
    if (name == "channelsearch") {
        const auto found = client.channelSearch("UCBJycsmduvYEL83R_U4JriQ", "iphone");
        if (check(found, name.c_str())) {
            report(!found.value().items.empty(), name, std::to_string(found.value().items.size()) + " videos");
        }
        return true;
    }
    if (name == "transcript") {
        const auto lines = client.transcript("arj7oStGLkU");
        if (check(lines, name.c_str())) {
            const auto headings = std::count_if(lines.value().begin(), lines.value().end(),
                                                [](const TranscriptLine& line) { return line.heading; });
            report(lines.value().size() > 20, name,
                   std::to_string(lines.value().size()) + " lines, " + std::to_string(headings) + " chapters, " +
                       lines.value()[1].text.substr(0, 60));
        }
        return true;
    }
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    std::string oldConfig;
    std::string markWatched;
    std::string dumpFeed;  // "BROWSEID=FILE": with --old-config, only that feed's raw reply, written to FILE
    std::vector<std::string> only;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--old-config" && i + 1 < argc) {
            oldConfig = argv[++i];
        } else if (std::string(argv[i]) == "--mark-watched" && i + 1 < argc) {
            markWatched = argv[++i];
        } else if (std::string(argv[i]) == "--dump-feed" && i + 1 < argc) {
            dumpFeed = argv[++i];
        } else if (std::string(argv[i]) == "--only" && i + 1 < argc) {
            only.push_back(argv[++i]);
        } else {
            std::fprintf(stderr, "usage: playtube_yt_check [--old-config FILE] [--mark-watched VIDEO_ID] [--only FEATURE]\n");
            return 2;
        }
    }
    net::globalInit();
    net::HttpConfig config;
    config.caFile = PLAYTUBE_CA_FILE;
    const net::HttpClient http(config);
    const Client client(http, Endpoints{}, "fr", "FR");
    if (!only.empty()) {
        for (const std::string& name : only) {
            pause();
            if (!checkFeature(name, http, client)) {
                report(false, name, "unknown feature");
            }
        }
        return failures == 0 ? 0 : 1;
    }
    if (!dumpFeed.empty()) {  // one signed-in request, nothing else asked
        const std::size_t cut = dumpFeed.find('=');
        if (oldConfig.empty() || cut == std::string::npos) {
            std::fprintf(stderr, "--dump-feed BROWSEID=FILE needs --old-config\n");
            return 2;
        }
        const Auth auth(http, Endpoints{});
        Account account("");
        report(account.importFromOld(oldConfig), "account", "sign-in imported");
        const auto reply = account.withToken(auth, std::time(nullptr), [&](const std::string& token) {
            return client.browseRaw(dumpFeed.substr(0, cut), token);
        });
        if (check(reply, "dump")) {
            std::FILE* file = std::fopen(dumpFeed.substr(cut + 1).c_str(), "wb");
            if (file != nullptr) {
                std::fwrite(reply.value().data(), 1, reply.value().size(), file);
                std::fclose(file);
            }
            report(file != nullptr, "dump", std::to_string(reply.value().size()) + " bytes");
        }
        return 0;
    }

    std::string videoId;
    std::string liveId;
    std::string channelId;
    const auto search = client.search("lofi hip hop");
    if (check(search, "search")) {
        for (const Video& v : search.value().items) {
            std::string& slot = v.live ? liveId : videoId;
            if (slot.empty()) {
                slot = v.id;
            }
            if (channelId.empty()) {
                channelId = v.channelId;
            }
        }
        report(!search.value().items.empty() && !search.value().continuation.empty(), "search",
               std::to_string(search.value().items.size()) + " videos, live " + liveId);
        const auto more = client.searchMore(search.value().continuation);
        if (check(more, "search more")) {
            report(!more.value().items.empty(), "search more", std::to_string(more.value().items.size()) + " videos");
        }
    }
    {  // the filters: Shorts only; the most viewed videos of the week
        SearchFilters shortsOnly;
        shortsOnly.type = SearchFilters::Type::Short;
        const auto shorts = client.search("lofi", {}, searchParams(shortsOnly));
        if (check(shorts, "search shorts")) {
            const auto& items = shorts.value().items;
            const bool all = !items.empty() && std::all_of(items.begin(), items.end(), [](const Video& v) {
                return v.isShort;
            });
            report(all, "search shorts", std::to_string(items.size()) + " Shorts");
        }
        SearchFilters week;
        week.sort = SearchFilters::Sort::Views;
        week.upload = SearchFilters::Upload::Week;
        week.type = SearchFilters::Type::Video;
        const auto popular = client.search("lofi", {}, searchParams(week));
        if (check(popular, "search filtered")) {
            report(!popular.value().items.empty(), "search filtered",
                   std::to_string(popular.value().items.size()) + " videos of the week, most viewed first");
        }
    }
    if (!channelId.empty()) {
        const auto channel = client.channel(channelId);
        if (check(channel, "channel")) {
            report(!channel.value().channel.name.empty() && !channel.value().videos.items.empty(), "channel",
                   channel.value().channel.name + ", " + std::to_string(channel.value().videos.items.size()) +
                       " videos");
            const auto more = client.channelMore(channel.value().videos.continuation);
            if (check(more, "channel more")) {
                report(!more.value().items.empty(), "channel more",
                       std::to_string(more.value().items.size()) + " videos");
            }
        }
        for (const auto tab : {ChannelTab::Shorts, ChannelTab::Lives}) {
            const char* name = tab == ChannelTab::Shorts ? "channel shorts" : "channel lives";
            const auto page = client.channelTab(channelId, tab);
            if (check(page, name)) {
                report(true, name, std::to_string(page.value().items.size()) + " items");
            }
        }
        const auto playlists = client.channelPlaylists(channelId);
        if (check(playlists, "playlists")) {
            report(!playlists.value().items.empty(), "playlists",
                   std::to_string(playlists.value().items.size()) + " of the channel");
            if (!playlists.value().items.empty()) {
                const auto videos = client.playlist(playlists.value().items.front().id, {});
                if (check(videos, "playlist")) {
                    report(!videos.value().items.empty(), "playlist",
                           std::to_string(videos.value().items.size()) + " videos, more " +
                               (videos.value().continuation.empty() ? "no" : "yes"));
                }
            }
        }
    }
    if (!videoId.empty()) {
        const auto next = client.next(videoId);
        if (check(next, "next")) {
            report(!next.value().related.empty(), "next",
                   std::to_string(next.value().related.size()) + " related, by " + next.value().owner.name);
            const auto comments = client.comments(next.value().commentsContinuation);
            if (check(comments, "comments")) {
                const auto& items = comments.value().items;
                std::string replies = "no replies";
                for (const Comment& comment : items) {
                    if (!comment.repliesContinuation.empty()) {
                        const auto page = client.comments(comment.repliesContinuation);
                        replies = page.ok() ? std::to_string(page.value().items.size()) + " replies" : "replies failed";
                        break;
                    }
                }
                report(!items.empty() && !comments.value().continuation.empty(), "comments",
                       std::to_string(items.size()) + " comments, " + replies);
            }
        }
    }
    for (const char* id : {"dQw4w9WgXcQ", "jNQXAC9IVRw"}) {
        const auto streams = client.streams(id, 1080);
        if (check(streams, "streams")) {
            const Streams& s = streams.value();
            const std::string video = probe(http, s.video, s.userAgent);
            const std::string audio = s.audio.empty() ? "muxed" : probe(http, s.audio, s.userAgent);
            report(fetched(video) && (s.audio.empty() || fetched(audio)), "streams",
                   std::string(id) + " " + s.client + " " + std::to_string(s.height) + "p, video " + video +
                       ", audio " + audio + ", " + std::to_string(s.captions.size()) + " captions");            if (std::string(id) == "dQw4w9WgXcQ") {  // Return YouTube Dislike's counts
                const auto votes = client.votes(id);
                if (check(votes, "dislikes")) {
                    report(votes.value().dislikes > 0, "dislikes",
                           std::to_string(votes.value().likes) + " likes, " + std::to_string(votes.value().dislikes) +
                               " dislikes");
                }
            }
            if (std::string(id) == "dQw4w9WgXcQ") {  // the seek preview's pictures
                const auto board = parseStoryboard(s.storyboardSpec, s.durationSeconds);
                const std::string sheet = board ? probe(http, board->sheetUrl(0), s.userAgent) : "no storyboard";
                report(board.has_value() && fetched(sheet), "storyboard",
                       board ? std::to_string(board->width) + "x" + std::to_string(board->height) + ", " +
                                   std::to_string(board->count) + " pictures, sheet " + sheet
                             : sheet);
            }
        }
    }
    if (!liveId.empty()) {
        const auto live = client.streams(liveId, 1080);
        if (check(live, "live")) {
            const std::string hls = probe(http, live.value().hls, live.value().userAgent);
            report(live.value().live && fetched(hls), "live", live.value().client + ", playlist " + hls);
        }
        const auto page = client.next(liveId);
        if (check(page, "live chat")) {
            const auto chat = client.liveChat(page.value().liveChat);
            if (check(chat, "live chat")) {
                const auto more = client.liveChat(chat.value().continuation);
                report(!chat.value().continuation.empty() && more.ok(), "live chat",
                       std::to_string(chat.value().messages.size()) + " messages, next page in " +
                           std::to_string(chat.value().waitMs) + " ms");
            }
        }
    }
    const auto suggestions = client.suggestions("lofi");
    if (check(suggestions, "suggestions")) {
        report(!suggestions.value().empty(), "suggestions", std::to_string(suggestions.value().size()) + " entries");
    }
    const auto segments = client.segments("dQw4w9WgXcQ", {"sponsor", "selfpromo", "interaction", "intro", "outro",
                                                          "music_offtopic"});
    if (check(segments, "sponsorblock")) {
        report(true, "sponsorblock", std::to_string(segments.value().size()) + " segments");
    }

    if (!oldConfig.empty()) {
        const Auth auth(http, Endpoints{});
        Account account("");  // in memory only; never signed out here: that would revoke the previous app's sign-in
        report(account.importFromOld(oldConfig), "account", "sign-in imported");
        const std::int64_t now = std::time(nullptr);
        const auto name = account.withToken(auth, now, [&](const std::string& token) {
            return client.accountName(token);
        });
        if (check(name, "account")) {
            report(true, "account", "name of " + std::to_string(name.value().size()) + " bytes");
        }
        const auto state = account.withToken(auth, now, [&](const std::string& token) {
            return client.videoState("dQw4w9WgXcQ", token);
        });
        if (check(state, "rating")) {
            report(!state.value().channelId.empty(), "rating",
                   "likes " + state.value().likesText + ", subscription read");
        }
        const auto choices = account.withToken(auth, now, [&](const std::string& token) {
            return client.playlistChoices("dQw4w9WgXcQ", token);
        });
        if (check(choices, "save to")) {
            report(!choices.value().empty(), "save to", std::to_string(choices.value().size()) + " playlists");
        }
        const auto tracking = account.withToken(auth, now, [&](const std::string& token) {
            return client.playbackTracking("dQw4w9WgXcQ", token, "playtubeCheck000");
        });
        if (check(tracking, "tracking")) {
            report(!tracking.value().watchtimeUrl.empty(), "tracking", "playback and watch time addresses");
        }
        if (!markWatched.empty()) {
            const auto marked = account.withToken(auth, now, [&](const std::string& token) {
                const unsigned char random[16] = {static_cast<unsigned char>(now), 7, 13, 21, 34, 55, 89, 144, 233,
                                                  17, 99, 3, 250, 61, 42, static_cast<unsigned char>(now >> 8)};
                const std::string nonce = youtube::playbackNonce(random);
                auto where = client.playbackTracking(markWatched, token, nonce);
                if (!where.ok()) {
                    return core::Result<core::Unit>(where.error());
                }
                auto started = client.report(youtube::playbackReportUrl(where.value().playbackUrl, nonce, 0), token);
                if (!started.ok() || where.value().watchtimeUrl.empty()) {
                    return started;
                }
                return client.report(youtube::watchtimeReportUrl(where.value().watchtimeUrl, nonce, 0, 30, false),
                                     token);
            });
            if (check(marked, "mark watched")) {
                const auto history = account.withToken(auth, now, [&](const std::string& token) {
                    return client.feed("FEhistory", token);
                });
                if (check(history, "mark watched")) {
                    const auto& items = history.value().items;
                    report(!items.empty() && items.front().id == markWatched, "mark watched",
                           items.empty() ? "empty history" : "history starts with " + items.front().id);
                }
            }
        }
        for (const char* feed : {"FEwhat_to_watch", "FEsubscriptions", "FEhistory", "VLWL", "FEplaylist_aggregation"}) {
            const auto page = account.withToken(auth, now, [&](const std::string& token) {
                return client.feed(feed, token);
            });
            if (check(page, feed)) {
                report(!page.value().items.empty(), feed, std::to_string(page.value().items.size()) + " videos");
            }
        }
    }
    std::printf("%s\n", failures == 0 ? "all good" : (std::to_string(failures) + " failed").c_str());
    return failures == 0 ? 0 : 1;
}
