#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core/json.hpp"
#include "net/http.hpp"
#include "support/fake_server.hpp"
#include "support/files.hpp"
#include "youtube/client.hpp"
#include "youtube/parse.hpp"
#include "youtube/proto.hpp"

using namespace playtube;
using namespace playtube::youtube;

namespace {

std::string fixture(const std::string& name) { return test::readFixture("youtube/" + name); }

class FakeApi {
public:
    struct Call {
        std::string endpoint;
        std::string client;
        std::string authorization;
        std::string body;
        std::string field(const char* key) const {
            const auto doc = core::json::Document::parse(body);
            return doc ? core::json::string(doc->root(), key) : std::string();
        }
    };

    FakeApi() {
        server_.http().Post(R"(/youtubei/v1/(.+))", [this](const httplib::Request& req, httplib::Response& res) {
            std::lock_guard<std::mutex> lock(mutex_);
            Call call;
            call.endpoint = req.matches[1];
            call.authorization = req.get_header_value("Authorization");
            call.body = req.body;
            const auto doc = core::json::Document::parse(req.body);
            const auto root = doc ? doc->root() : nullptr;
            call.client = core::json::string(core::json::field(core::json::field(root, "context"), "client"),
                                             "clientName");
            calls_.push_back(call);
            const auto found = replies_.find(call.endpoint);
            if (found == replies_.end()) {
                res.status = 404;
                return;
            }
            res.set_content(found->second, "application/json");
        });
        server_.http().Get("/api/timedtext", [this](const httplib::Request& req, httplib::Response& res) {
            std::lock_guard<std::mutex> lock(mutex_);
            Call call;
            call.endpoint = "timedtext";
            call.body = req.target;
            calls_.push_back(call);
            res.set_content(replies_["timedtext"], "application/json");
        });
        server_.start();
    }

    void answer(const std::string& endpoint, std::string reply) {
        std::lock_guard<std::mutex> lock(mutex_);
        replies_[endpoint] = std::move(reply);
    }
    std::string baseUrl() const { return server_.baseUrl(); }
    std::vector<Call> calls() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return calls_;
    }
    Call last() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return calls_.empty() ? Call{} : calls_.back();
    }

private:
    mutable std::mutex mutex_;
    std::map<std::string, std::string> replies_;
    std::vector<Call> calls_;
    test::FakeServer server_{test::TlsMode::CaSigned};
};

net::HttpClient testHttp() {
    net::HttpConfig config;
    config.caFile = test::fixturePath("tls/ca.crt");
    return net::HttpClient(config);
}

Endpoints at(const FakeApi& api) {
    Endpoints endpoints;
    endpoints.youtube = api.baseUrl();
    return endpoints;
}

PlayerReply fourK() {
    auto reply = parsePlayer(fixture("player_4k.json"));
    REQUIRE(reply.ok());
    return std::move(reply.value());
}

}  // namespace

TEST_CASE("proto: the parameters YouTube's own pages carry") {
    using proto::Message;
    CHECK(proto::params(Message().text(2, "dQw4w9WgXcQ").message(5, Message()).number(10, 7)) ==
          "EgtkUXc0dzlXZ1hjUSoAUAc%3D");
    CHECK(proto::params(Message().message(149, Message().text(1, "dQw4w9WgXcQ").number(3, 2))) ==
          "qgkPCgtkUXc0dzlXZ1hjURgC");
}

TEST_CASE("qualities: every codec and size offered, the highest first, HDR told apart") {
    const auto list = offeredQualities(fourK());
    REQUIRE(list.size() == 30);
    CHECK(list.front().height == 2160);
    CHECK(list.front().fps == 60);
    CHECK(list.front().hdr);
    CHECK(list.front().codec == VideoCodec::Av1);
    CHECK(list.front().label == "2160p60 HDR");
    CHECK(list.back().height == 144);
    CHECK(std::count_if(list.begin(), list.end(), [](const Quality& q) { return q.height == 1080; }) == 4);
    CHECK(std::none_of(list.begin(), list.end(),
                       [](const Quality& q) { return q.codec == VideoCodec::H264 && q.height > 1080; }));
}

TEST_CASE("qualities: the default choice is unchanged, a preference opens the others") {
    const PlayerReply reply = fourK();
    const auto plain = chooseStreams(reply, 1080);
    REQUIRE(plain);
    CHECK(plain->video == "https://media.example/299");
    CHECK(plain->qualities.size() == 30);
    REQUIRE(plain->quality);
    CHECK(plain->quality->itag == 299);

    StreamPreference wanted;
    CHECK(chooseStreams(reply, wanted)->video == plain->video);
    wanted.maxHeight = 2160;
    CHECK(chooseStreams(reply, wanted)->video == "https://media.example/299");
    wanted.codecs = {VideoCodec::Av1, VideoCodec::Vp9, VideoCodec::H264};
    const auto four = chooseStreams(reply, wanted);
    REQUIRE(four);
    CHECK(four->video == "https://media.example/315");
    CHECK(four->audio == "https://media.example/140");
    CHECK(four->height == 2160);
    wanted.hdr = true;
    CHECK(chooseStreams(reply, wanted)->video == "https://media.example/701");
    wanted.codecs = {VideoCodec::Vp9};
    CHECK(chooseStreams(reply, wanted)->video == "https://media.example/337");
    wanted.maxHeight = 480;
    CHECK(chooseStreams(reply, wanted)->video == "https://media.example/244");
    wanted.preferHighFps = true;
    CHECK(chooseStreams(reply, wanted)->video == "https://media.example/333");
    wanted.itag = 308;
    const auto exact = chooseStreams(reply, wanted);
    CHECK(exact->video == "https://media.example/308");
    CHECK(exact->quality->label == "1440p60");
}

TEST_CASE("qualities: an upright video counts by its short side") {
    PlayerReply reply;
    reply.playable = true;
    for (const auto& [itag, width] : std::vector<std::pair<int, int>>{{137, 1080}, {136, 720}}) {
        Format f;
        f.itag = itag;
        f.width = width;
        f.height = width * 16 / 9;
        f.mimeType = "video/mp4; codecs=\"avc1.640028\"";
        f.url = "https://media.example/" + std::to_string(itag);
        reply.formats.push_back(f);
    }
    Format audio;
    audio.itag = 140;
    audio.mimeType = "audio/mp4; codecs=\"mp4a.40.2\"";
    audio.url = "https://media.example/140";
    reply.formats.push_back(audio);
    StreamPreference wanted;
    const auto chosen = chooseStreams(reply, wanted);
    REQUIRE(chosen);
    CHECK(chosen->quality->height == 1080);
    CHECK(chosen->video == "https://media.example/137");
}

TEST_CASE("comments: both orders from the video page, the owner's badge, the related videos' avatars") {
    const auto next = parseNext(fixture("next_comment_sorts.json"));
    REQUIRE(next.ok());
    CHECK_FALSE(next.value().commentsTop.empty());
    CHECK_FALSE(next.value().commentsNewest.empty());
    CHECK(next.value().commentsTop != next.value().commentsNewest);
    CHECK_FALSE(next.value().commentsCountText.empty());
    CHECK(next.value().owner.verified);
    REQUIRE(next.value().related.size() == 1);
    CHECK(next.value().related[0].channelAvatar.rfind("https://yt3.", 0) == 0);
    CHECK(next.value().related[0].channelId.rfind("UC", 0) == 0);
}

TEST_CASE("comments: pinned, hearted, by the owner, and what the actions need") {
    const auto page = parseComments(fixture("comments_flags.json"));
    REQUIRE(page.ok());
    REQUIRE(page.value().items.size() == 3);
    const Comment& first = page.value().items[0];
    CHECK(first.pinned);
    CHECK(first.pinnedText == "Pinned by @mkbhd");
    CHECK(first.authorIsOwner);
    CHECK(first.authorVerified);
    CHECK_FALSE(first.hearted);
    CHECK(first.rating == Rating::None);
    CHECK(first.authorChannelId.rfind("UC", 0) == 0);
    const Comment& second = page.value().items[1];
    CHECK_FALSE(second.pinned);
    CHECK_FALSE(second.authorIsOwner);
    CHECK(second.hearted);
    CHECK(second.rating == Rating::Like);
    CHECK(second.likeAction == "like-1");
    CHECK(second.unlikeAction == "unlike-1");
    CHECK(second.dislikeAction == "dislike-1");
    CHECK(second.undislikeAction == "undislike-1");
    CHECK(second.replyParams == "reply-1");
    CHECK(second.deleteAction == "delete-1");
    CHECK_FALSE(page.value().items[2].hearted);
    CHECK(page.value().items[2].likeAction.empty());
    CHECK_FALSE(page.value().continuation.empty());
    CHECK_FALSE(page.value().sortTop.empty());
    CHECK_FALSE(page.value().sortNewest.empty());
    CHECK_FALSE(page.value().countText.empty());
    CHECK(page.value().createParams == "create-1");
}

TEST_CASE("comments: the TV client's shape") {
    const auto page = parseComments(fixture("tv_comments.json"));
    REQUIRE(page.ok());
    REQUIRE(page.value().items.size() == 2);
    const Comment& first = page.value().items[0];
    CHECK_FALSE(first.id.empty());
    CHECK_FALSE(first.text.empty());
    CHECK(first.author.rfind("@viewer", 0) == 0);
    CHECK(first.pinned);
    CHECK(first.authorIsOwner);
    CHECK(first.rating == Rating::Like);
    CHECK(first.likeAction == "tv-like");
    CHECK(first.unlikeAction == "tv-unlike");
    CHECK(first.dislikeAction == "tv-dislike");
    CHECK(first.undislikeAction == "tv-undislike");
    CHECK_FALSE(page.value().items[1].pinned);
    CHECK_FALSE(page.value().continuation.empty());
}

TEST_CASE("tiles: the menu's feedback, the channel, a playlist entry; the newer menu is a second request") {
    const auto page = parseTiles(fixture("tv_tile_menus.json"));
    REQUIRE(page.ok());
    REQUIRE(page.value().items.size() == 4);
    const Video& home = page.value().items[0];
    CHECK(home.feedbackNotInterested == "not-interested-1");
    CHECK(home.feedbackDontRecommend == "dont-recommend-1");
    CHECK(home.feedbackRemove.empty());
    CHECK(home.channelId == "UCdemoChannel00000000001");
    const Video& history = page.value().items[1];
    CHECK(history.feedbackRemove == "remove-1");
    CHECK(history.feedbackNotInterested.empty());
    CHECK(history.feedbackDontRecommend.empty());
    CHECK(page.value().items[2].setVideoId == "set-1");
    const Video& newer = page.value().items[3];
    CHECK(newer.menuPanelId == "tile-menu");
    CHECK(newer.menuPanelParams == "menu-params-4");
    CHECK(newer.feedbackNotInterested.empty());

    FakeApi api;
    api.answer("get_panel", fixture("tv_menu_panel.json"));
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto own = client.tileMenu(home, "demo-token");
    REQUIRE(own.ok());
    CHECK(own.value().dontRecommend == "dont-recommend-1");
    CHECK(api.calls().empty());
    const auto asked = client.tileMenu(newer, "demo-token");
    REQUIRE(asked.ok());
    CHECK(asked.value().notInterested == "not-interested-1");
    CHECK(asked.value().dontRecommend == "dont-recommend-1");
    CHECK(asked.value().channelId == "UCdemoChannel00000000004");
    CHECK(api.last().client == "TVHTML5");
    CHECK(api.last().authorization == "Bearer demo-token");
    CHECK(api.last().field("panelId") == "tile-menu");
    CHECK(api.last().field("params") == "menu-params-4");
}

TEST_CASE("comments: signed in, the TV client asks") {
    FakeApi api;
    api.answer("next", fixture("tv_comments.json"));
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto page = client.commentsSignedIn("token-1", "demo-token");
    REQUIRE(page.ok());
    CHECK(page.value().items.size() == 2);
    CHECK(api.last().client == "TVHTML5");
    CHECK(api.last().field("continuation") == "token-1");
}

TEST_CASE("search results and channel pages carry the channel's avatar and badge") {
    const auto search = parseSearch(fixture("search_corrected.json"));
    REQUIRE(search.ok());
    REQUIRE(search.value().items.size() == 1);
    CHECK(search.value().items[0].channelAvatar.rfind("https://yt3.", 0) == 0);
    CHECK(search.value().items[0].channelVerified);
    const auto channel = parseChannel(fixture("channel.json"));
    REQUIRE(channel.ok());
    REQUIRE_FALSE(channel.value().videos.items.empty());
    CHECK(channel.value().videos.items[0].channelAvatar == channel.value().channel.avatar);
    CHECK(channel.value().channel.verified);
}

TEST_CASE("related videos: the next page") {
    const auto next = parseNext(fixture("next.json"));
    REQUIRE(next.ok());
    CHECK_FALSE(next.value().relatedContinuation.empty());
    FakeApi api;
    api.answer("next", fixture("related_more.json"));
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto more = client.relatedMore(next.value().relatedContinuation);
    REQUIRE(more.ok());
    CHECK(more.value().items.size() == 2);
    CHECK_FALSE(more.value().continuation.empty());
    CHECK(api.last().client == "WEB");
    CHECK(api.last().field("continuation") == next.value().relatedContinuation);
}

TEST_CASE("channel home: its sections, the video at the top, the tabs") {
    FakeApi api;
    api.answer("browse", fixture("channel_home.json"));
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto home = client.channelHome("UCBJycsmduvYEL83R_U4JriQ");
    REQUIRE(home.ok());
    const ChannelHome& h = home.value();
    CHECK(h.channel.name == "Marques Brownlee");
    CHECK(h.channel.verified);
    REQUIRE(h.featured.size() == 1);
    CHECK(h.featured[0].id == "UuPoIBXOttw");
    CHECK(h.tabs.size() == 8);
    CHECK(h.tabs[0].selected);
    CHECK_FALSE(h.aboutContinuation.empty());
    REQUIRE(h.sections.size() >= 4);
    CHECK(h.sections[0].title == "Videos");
    CHECK(h.sections[0].items.size() == 2);
    bool channels = false;
    bool shorts = false;
    bool posts = false;
    bool playlist = false;
    for (const Section& section : h.sections) {
        channels = channels || (!section.items.empty() && section.items[0].isChannel);
        shorts = shorts || (!section.items.empty() && section.items[0].isShort);
        posts = posts || !section.posts.empty();
        playlist = playlist || section.browseId.rfind("VLPL", 0) == 0;
    }
    CHECK(channels);
    CHECK(shorts);
    CHECK(posts);
    CHECK(playlist);
    CHECK(api.last().field("browseId") == "UCBJycsmduvYEL83R_U4JriQ");
}

TEST_CASE("channel: About, and its links without YouTube's detour") {
    const auto about = parseChannelAbout(fixture("channel_about.json"));
    REQUIRE(about.ok());
    CHECK(about.value().country == "United States");
    CHECK(about.value().joinedText == "Joined Mar 21, 2008");
    CHECK(about.value().viewsText == "5,981,025,034 views");
    CHECK_FALSE(about.value().description.empty());
    REQUIRE(about.value().links.size() == 5);
    CHECK(about.value().links[0].title == "Twitter");
    CHECK(about.value().links[0].url.rfind("http", 0) == 0);
    CHECK(about.value().links[0].url.find("youtube.com/redirect") == std::string::npos);
    CHECK_FALSE(parseChannelAbout("{}").ok());
}

TEST_CASE("channel: the orders of its videos") {
    const auto page = parseChannel(fixture("channel_sorts.json"));
    REQUIRE(page.ok());
    REQUIRE(page.value().sorts.size() == 3);
    CHECK(page.value().sorts[0].label == "Latest");
    CHECK(page.value().sorts[0].selected);
    CHECK(page.value().sorts[1].label == "Popular");
    CHECK_FALSE(page.value().sorts[1].token.empty());
    CHECK(page.value().sorts[2].label == "Oldest");
}

TEST_CASE("posts: pictures, a video, a poll, a shared one, and one post's comments") {
    const auto page = parsePosts(fixture("channel_posts.json"));
    REQUIRE(page.ok());
    const auto& items = page.value().items;
    REQUIRE(items.size() == 5);
    CHECK(items[0].author == "Marques Brownlee");
    CHECK(items[0].channelId == "UCBJycsmduvYEL83R_U4JriQ");
    CHECK(items[0].likesText == "12K");
    CHECK(items[0].commentsText == "1K");
    CHECK(items[0].images.size() == 1);
    CHECK_FALSE(items[0].detailParams.empty());
    CHECK(items[1].images.size() > 1);
    CHECK(items[2].attached.size() == 1);
    REQUIRE(items[3].poll.size() == 2);
    CHECK(items[3].poll[0].text == "First");
    CHECK(items[3].poll[0].percentText == "64%");
    CHECK(items[3].poll[1].ratio == doctest::Approx(0.36));
    CHECK(items[3].pollVotesText == "12K votes");
    CHECK(items[4].text == "new updates for the week!");
    CHECK_FALSE(items[4].sharedText.empty());
    CHECK_FALSE(items[4].sharedAuthor.empty());
    CHECK_FALSE(page.value().continuation.empty());

    const auto detail = parsePostDetail(fixture("post_detail.json"));
    REQUIRE(detail.ok());
    CHECK(detail.value().post.id == items[0].id);
    CHECK_FALSE(detail.value().commentsContinuation.empty());
}

TEST_CASE("channel: a search inside it") {
    FakeApi api;
    api.answer("browse", fixture("channel_search.json"));
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto found = client.channelSearch("UCBJycsmduvYEL83R_U4JriQ", "iphone review");
    REQUIRE(found.ok());
    CHECK(found.value().items.size() >= 2);
    CHECK(api.last().field("query") == "iphone review");
}

TEST_CASE("transcript: timed lines under their chapters") {
    FakeApi api;
    api.answer("get_panel", fixture("transcript_panel.json"));
    api.answer("timedtext", fixture("captions_json3.json"));
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto lines = client.transcript("dQw4w9WgXcQ");
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 6);
    CHECK(lines.value()[0].heading);
    CHECK(lines.value()[0].text == "Chapter 1: Introduction");
    CHECK(lines.value()[1].text == "Line 1");
    CHECK(lines.value()[1].end > lines.value()[1].start);
    CHECK(lines.value()[3].heading);
    CHECK(api.last().field("params") == "qgkPCgtkUXc0dzlXZ1hjURgC");
    CHECK(parseTranscriptPanel("{}").error().kind == core::ErrorKind::NotFound);

    CaptionTrack track;
    track.url = api.baseUrl() + "/api/timedtext?v=dQw4w9WgXcQ&fmt=srv3&lang=en";
    const auto captions = client.transcript(track, "agent");
    REQUIRE(captions.ok());
    REQUIRE(captions.value().size() == 2);
    CHECK(captions.value()[0].text == "Hello there");
    CHECK(captions.value()[0].end == doctest::Approx(4.0));
    CHECK(captions.value()[1].text == "second line");
    CHECK(api.last().body == "/api/timedtext?v=dQw4w9WgXcQ&lang=en&fmt=json3");
}

TEST_CASE("video page: most replayed, what follows, the cards") {
    const auto next = parseNext(fixture("next_extras.json"));
    REQUIRE(next.ok());
    const NextReply& reply = next.value();
    REQUIRE(reply.heatmap.size() == 4);
    CHECK(reply.heatmap[0].intensity == doctest::Approx(1.0));
    CHECK(reply.heatmap[1].start == doctest::Approx(2.14));
    CHECK(reply.heatmap[1].duration == doctest::Approx(2.14));
    CHECK(reply.mostReplayedAt == doctest::Approx(2.14));
    REQUIRE(reply.endScreen.size() == 2);
    CHECK(reply.endScreen[0].id == "o8VFRJR7Aqg");
    CHECK(reply.endScreen[0].channelName == "Moxie");
    CHECK(reply.endScreen[0].viewsText == "8.8M views");
    CHECK(reply.endScreen[0].durationSeconds == 37 * 60 + 27);
    REQUIRE(reply.upNext.size() == 1);
    CHECK(reply.upNext[0].id == "yPYZpwSpKmA");
    CHECK(reply.upNext[0].channelName == "Rick Astley");
    REQUIRE(reply.cards.size() == 1);
    CHECK_FALSE(reply.cards[0].title.empty());
    CHECK(reply.cards[0].url.rfind("http", 0) == 0);
    CHECK(reply.cards[0].url.find("redir_token") == std::string::npos);
    CHECK(parseNext(fixture("next.json")).value().mostReplayedAt == doctest::Approx(-1));
}

TEST_CASE("explore: gaming's games and trending videos, music's stations, a page's tabs") {
    FakeApi api;
    api.answer("browse", fixture("explore_gaming.json"));
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto gaming = client.explore(ExploreTopic::Gaming);
    REQUIRE(gaming.ok());
    CHECK(gaming.value().title == "Gaming");
    REQUIRE(gaming.value().sections.size() == 2);
    const Section& games = gaming.value().sections[0];
    CHECK(games.title == "Top live games");
    REQUIRE(games.items.size() == 2);
    CHECK(games.items[0].isChannel);
    CHECK(games.items[0].title == "Grand Theft Auto V");
    CHECK(games.items[0].id == "UCOquqcRMJmURiGfEnaitptg");
    const Section& trending = gaming.value().sections[1];
    CHECK(trending.title == "Trending videos");
    CHECK(trending.params == "Egh0cmVuZGluZw%3D%3D");
    REQUIRE(trending.items.size() == 2);
    CHECK_FALSE(trending.items[0].channelName.empty());
    CHECK(trending.items[0].durationSeconds > 0);
    CHECK(api.last().field("browseId") == "UCOpNcN46UbXVtpKMrmU4Abg");
    CHECK(api.last().body.find("\"params\"") == std::string::npos);

    const auto music = parseExplore(fixture("explore_music.json"));
    REQUIRE(music.ok());
    REQUIRE(music.value().sections.size() == 1);
    REQUIRE(music.value().sections[0].items.size() == 3);
    CHECK(music.value().sections[0].items[0].playlist);
    CHECK_FALSE(music.value().sections[0].items[0].mix);
    CHECK_FALSE(music.value().sections[0].items[1].playlist);
    CHECK(music.value().tabs.size() == 6);
    CHECK(music.value().tabs[1].browseId == "FEnews_destination");
}

TEST_CASE("hashtag: its page, asked by name") {
    FakeApi api;
    api.answer("browse", fixture("hashtag.json"));
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto page = client.hashtag("#synthwave");
    REQUIRE(page.ok());
    CHECK(page.value().title == "#synthwave");
    CHECK(page.value().infoText.rfind("959K videos", 0) == 0);
    CHECK(page.value().videos.items.size() == 2);
    CHECK_FALSE(page.value().videos.continuation.empty());
    CHECK(api.last().field("browseId") == "FEhashtag");
    CHECK(api.last().field("params") == "6gUNCglzeW50aHdhdmUYAQ%3D%3D");
}

TEST_CASE("mix: the endless list of a video") {
    FakeApi api;
    api.answer("next", fixture("mix.json"));
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto mix = client.mix("dQw4w9WgXcQ");
    REQUIRE(mix.ok());
    CHECK(mix.value().id == "RDdQw4w9WgXcQ");
    CHECK(mix.value().endless);
    REQUIRE(mix.value().items.size() == 3);
    CHECK(mix.value().items[1].id == "E9de-cmycx8");
    CHECK(mix.value().items[1].channelName == "Rick Astley");
    CHECK(mix.value().items[1].setVideoId == "289F4A46DF0A30D2");
    CHECK(api.last().field("playlistId") == "RDdQw4w9WgXcQ");
    REQUIRE(client.mix("E9de-cmycx8", "RDdQw4w9WgXcQ", 24).ok());
    CHECK(api.last().body.find("\"playlistIndex\":24") != std::string::npos);
    CHECK_FALSE(parseMix("{}").ok());
}

TEST_CASE("search: the corrected words, did you mean, mixes set aside") {
    const auto corrected = parseSearch(fixture("search_corrected.json"));
    REQUIRE(corrected.ok());
    CHECK(corrected.value().correctedQuery == "minecraft redstone tutorial");
    CHECK(corrected.value().originalQuery == "minecarft redstone tutroial");
    CHECK(corrected.value().originalParams == "QgIIAQ%3D%3D");
    const auto page = parseSearch(fixture("search_mix.json"));
    REQUIRE(page.ok());
    CHECK(page.value().didYouMean == "daft punk");
    CHECK(page.value().items.empty());
    REQUIRE(page.value().mixes.size() == 1);
    CHECK(page.value().mixes[0].title == "Mix - Daft Punk");
    CHECK(page.value().mixes[0].firstVideoId == "FGBhQbmPwH8");
}

TEST_CASE("account actions: nothing is asked without a sign-in") {
    FakeApi api;
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    Comment comment;
    comment.id = "comment-1";
    comment.deleteAction = "delete-1";
    Video video;
    video.id = "demoVideo01";
    video.feedbackRemove = "remove-1";
    const auto refused = [](const auto& result) {
        return !result.ok() && result.error().kind == core::ErrorKind::Unauthorized;
    };
    CHECK(refused(client.postComment("demoVideo01", "hello", "")));
    CHECK(refused(client.replyToComment("demoVideo01", comment, "hello", "")));
    CHECK(refused(client.rateComment("demoVideo01", comment, Rating::Like, "")));
    CHECK(refused(client.deleteComment(comment, "")));
    CHECK(refused(client.createPlaylist("x", Privacy::Private, "", "")));
    CHECK(refused(client.deletePlaylist("PLdemo", "")));
    CHECK(refused(client.renamePlaylist("PLdemo", "x", "")));
    CHECK(refused(client.savePlaylist("PLdemo", true, "")));
    CHECK(refused(client.removeFromHistory(video, "")));
    CHECK(refused(client.clearHistory("")));
    CHECK(refused(client.notifications("")));
    CHECK(refused(client.sendFeedback("t", "")));
    CHECK(refused(client.sendChatMessage("v", "c", "hello", "")));
    CHECK(api.calls().empty());
}

TEST_CASE("comments: post, reply, rate and delete") {
    FakeApi api;
    api.answer("comment/create_comment", R"({"actionResult":{"status":"STATUS_SUCCEEDED"}})");
    api.answer("comment/create_comment_reply", R"({"actionResult":{"status":"STATUS_SUCCEEDED"}})");
    api.answer("comment/perform_comment_action", R"({"actionResults":[{"status":"STATUS_SUCCEEDED"}]})");
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    REQUIRE(client.postComment("dQw4w9WgXcQ", "Nice \"one\"\nreally", "demo-token").ok());
    CHECK(api.last().endpoint == "comment/create_comment");
    CHECK(api.last().client == "TVHTML5");
    CHECK(api.last().authorization == "Bearer demo-token");
    CHECK(api.last().field("commentText") == "Nice \"one\"\nreally");
    CHECK(api.last().field("createCommentParams") == "EgtkUXc0dzlXZ1hjUSoAUAc%3D");
    REQUIRE(client.postComment("dQw4w9WgXcQ", "x", "demo-token", "create-1").ok());
    CHECK(api.last().field("createCommentParams") == "create-1");

    Comment comment;
    comment.id = "comment-1";
    REQUIRE(client.replyToComment("dQw4w9WgXcQ", comment, "yes", "demo-token").ok());
    CHECK(api.last().endpoint == "comment/create_comment_reply");
    CHECK_FALSE(api.last().field("createReplyParams").empty());
    comment.replyParams = "reply-1";
    REQUIRE(client.replyToComment("dQw4w9WgXcQ", comment, "yes", "demo-token").ok());
    CHECK(api.last().field("createReplyParams") == "reply-1");

    REQUIRE(client.rateComment("dQw4w9WgXcQ", comment, Rating::Like, "demo-token").ok());
    CHECK(api.last().endpoint == "comment/perform_comment_action");
    comment.likeAction = "like-1";
    comment.unlikeAction = "unlike-1";
    REQUIRE(client.rateComment("dQw4w9WgXcQ", comment, Rating::Like, "demo-token").ok());
    CHECK(api.last().body.find(R"("actions":["like-1"])") != std::string::npos);
    const std::size_t asked = api.calls().size();
    CHECK(client.rateComment("dQw4w9WgXcQ", comment, Rating::None, "demo-token").ok());
    CHECK_FALSE(client.deleteComment(comment, "demo-token").ok());
    CHECK(api.calls().size() == asked);
    comment.rating = Rating::Like;
    REQUIRE(client.rateComment("dQw4w9WgXcQ", comment, Rating::None, "demo-token").ok());
    CHECK(api.last().body.find(R"("actions":["unlike-1"])") != std::string::npos);
    comment.rating = Rating::Dislike;
    CHECK_FALSE(client.rateComment("dQw4w9WgXcQ", comment, Rating::None, "demo-token").ok());
    comment.deleteAction = "delete-1";
    REQUIRE(client.deleteComment(comment, "demo-token").ok());
    CHECK(api.last().body.find(R"("actions":["delete-1"])") != std::string::npos);

    api.answer("comment/create_comment", R"({"actionResult":{"status":"STATUS_FAILED"}})");
    CHECK_FALSE(client.postComment("dQw4w9WgXcQ", "x", "demo-token").ok());
}

TEST_CASE("comments: the signed-in actions join the page on screen") {
    auto shown = parseComments(fixture("comments_flags.json"));
    auto own = parseComments(fixture("tv_comments.json"));
    REQUIRE(shown.ok());
    REQUIRE(own.ok());
    own.value().items[0].id = shown.value().items[2].id;
    adoptCommentActions(shown.value().items, own.value().items);
    CHECK(shown.value().items[2].likeAction == "tv-like");
    CHECK(shown.value().items[2].rating == Rating::Like);
    CHECK(shown.value().items[1].likeAction == "like-1");
    CHECK(shown.value().items[0].pinned);
}

TEST_CASE("playlists: create, rename, privacy, delete, remove, move, save") {
    FakeApi api;
    api.answer("playlist/create", R"({"playlistId":"PLnew"})");
    api.answer("playlist/delete", "{}");
    api.answer("browse/edit_playlist", R"({"status":"STATUS_SUCCEEDED"})");
    api.answer("like/like", "{}");
    api.answer("like/removelike", "{}");
    api.answer("browse", fixture("tv_playlist.json"));
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto made = client.createPlaylist("Mine", Privacy::Unlisted, "demoVideo01", "demo-token");
    REQUIRE(made.ok());
    CHECK(made.value() == "PLnew");
    CHECK(api.last().client == "TVHTML5");
    CHECK(api.last().field("title") == "Mine");
    CHECK(api.last().field("privacyStatus") == "UNLISTED");
    CHECK(api.last().body.find(R"("videoIds":["demoVideo01"])") != std::string::npos);
    REQUIRE(client.renamePlaylist("PLnew", "Other", "demo-token").ok());
    CHECK(api.last().field("playlistId") == "PLnew");
    CHECK(api.last().body.find(R"([{"action":"ACTION_SET_PLAYLIST_NAME","playlistName":"Other"}])") !=
          std::string::npos);
    REQUIRE(client.setPlaylistPrivacy("PLnew", Privacy::Public, "demo-token").ok());
    CHECK(api.last().body.find(R"("playlistPrivacy":"PUBLIC")") != std::string::npos);
    Video video;
    video.id = "demoVideo01";
    REQUIRE(client.removeFromPlaylist("PLnew", video, "demo-token").ok());
    CHECK(api.last().body.find(R"("action":"ACTION_REMOVE_VIDEO_BY_VIDEO_ID","removedVideoId":"demoVideo01")") !=
          std::string::npos);
    video.setVideoId = "set-1";
    REQUIRE(client.removeFromPlaylist("PLnew", video, "demo-token").ok());
    CHECK(api.last().body.find(R"("action":"ACTION_REMOVE_VIDEO","setVideoId":"set-1")") != std::string::npos);
    REQUIRE(client.movePlaylistVideo("PLnew", "set-1", "set-2", false, "demo-token").ok());
    CHECK(api.last().body.find(R"("setVideoId":"set-1","movedSetVideoIdPredecessor":"set-2")") != std::string::npos);
    REQUIRE(client.movePlaylistVideo("PLnew", "set-1", "set-2", true, "demo-token").ok());
    CHECK(api.last().body.find(R"("setVideoId":"set-1","movedSetVideoIdSuccessor":"set-2")") != std::string::npos);
    CHECK_FALSE(client.movePlaylistVideo("PLnew", "", "set-2", true, "demo-token").ok());
    REQUIRE(client.savePlaylist("PLother", true, "demo-token").ok());
    CHECK(api.last().endpoint == "like/like");
    CHECK(api.last().body.find(R"("target":{"playlistId":"PLother"})") != std::string::npos);
    REQUIRE(client.savePlaylist("PLother", false, "demo-token").ok());
    CHECK(api.last().endpoint == "like/removelike");
    REQUIRE(client.deletePlaylist("PLnew", "demo-token").ok());
    CHECK(api.last().endpoint == "playlist/delete");
    REQUIRE(client.likedVideos("demo-token").ok());
    CHECK(api.last().field("browseId") == "VLLL");
    api.answer("browse/edit_playlist", R"({"status":"STATUS_FAILED"})");
    CHECK_FALSE(client.renamePlaylist("PLnew", "Other", "demo-token").ok());
}

TEST_CASE("history: one video, everything, the pause") {
    FakeApi api;
    api.answer("feedback", R"({"feedbackResponses":[{"isProcessed":true}]})");
    api.answer("history/clear_watch_history", "{}");
    api.answer("history/clear_search_history", "{}");
    api.answer("history/pause_watch_history", "{}");
    api.answer("history/resume_watch_history", "{}");
    api.answer("browse", R"({"contents":{"buttons":[{"toggleButtonRenderer":{"isToggled":true,
        "defaultServiceEndpoint":{"pauseWatchHistoryEndpoint":{"hack":true}},
        "toggledServiceEndpoint":{"resumeWatchHistoryEndpoint":{"hack":true}}}}]}})");
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto page = parseTiles(fixture("tv_tile_menus.json"));
    REQUIRE(page.ok());
    REQUIRE(client.removeFromHistory(page.value().items[1], "demo-token").ok());
    CHECK(api.last().body.find(R"("feedbackTokens":["remove-1"])") != std::string::npos);
    const std::size_t asked = api.calls().size();
    CHECK_FALSE(client.removeFromHistory(page.value().items[0], "demo-token").ok());
    CHECK(api.calls().size() == asked);
    REQUIRE(client.clearHistory("demo-token").ok());
    CHECK(api.last().endpoint == "history/clear_watch_history");
    REQUIRE(client.clearSearchHistory("demo-token").ok());
    CHECK(api.last().endpoint == "history/clear_search_history");
    REQUIRE(client.setHistoryPaused(true, "demo-token").ok());
    CHECK(api.last().endpoint == "history/pause_watch_history");
    REQUIRE(client.setHistoryPaused(false, "demo-token").ok());
    CHECK(api.last().endpoint == "history/resume_watch_history");
    const auto paused = client.historyPaused("demo-token");
    REQUIRE(paused.ok());
    CHECK(paused.value());
    CHECK_FALSE(parseHistoryPaused("{}").ok());
    api.answer("feedback", R"({"feedbackResponses":[{"isProcessed":false}]})");
    CHECK_FALSE(client.removeFromHistory(page.value().items[1], "demo-token").ok());
}

TEST_CASE("notifications: the inbox, its count, a channel's bell") {
    FakeApi api;
    api.answer("notification/get_notification_menu", fixture("notifications.json"));
    api.answer("notification/get_unseen_count", R"({"unseenCount":7})");
    api.answer("notification/record_interactions", "{}");
    api.answer("notification/modify_channel_preference", "{}");
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto inbox = client.notifications("demo-token");
    REQUIRE(inbox.ok());
    REQUIRE(inbox.value().items.size() == 2);
    CHECK(inbox.value().items[0].text == "Demo uploaded: A new video");
    CHECK(inbox.value().items[0].videoId == "demoVideo01");
    CHECK(inbox.value().items[0].id == "9001");
    CHECK_FALSE(inbox.value().items[0].read);
    CHECK(inbox.value().items[1].read);
    CHECK(inbox.value().continuation == "more-notifications");
    CHECK(api.last().field("notificationsMenuRequestType") == "NOTIFICATIONS_MENU_REQUEST_TYPE_INBOX");
    REQUIRE(client.notificationsMore("more-notifications", "demo-token").ok());
    CHECK(api.last().field("ctoken") == "more-notifications");
    CHECK(client.unseenNotifications("demo-token").value() == 7);
    CHECK(parseUnseenCount(R"({"actions":[{"updateNotificationsUnseenCountAction":{"unseenCount":3}}]})").value() == 3);
    REQUIRE(client.hideNotification(inbox.value().items[0], "demo-token").ok());
    CHECK(api.last().field("serializedRecordNotificationInteractionsRequest") == "hide-1");

    const auto state = parseVideoState(fixture("tv_next_bell.json"));
    REQUIRE(state.ok());
    CHECK(state.value().bell == BellLevel::Personalized);
    REQUIRE(state.value().bellChoices.size() == 2);
    REQUIRE(client.setBell("UCuAXFkgsw1L7xaCfnd5JJOw", BellLevel::Personalized, "demo-token").ok());
    CHECK(api.last().field("params") == state.value().bellChoices[0].params);
    REQUIRE(client.setBell("UCuAXFkgsw1L7xaCfnd5JJOw", BellLevel::None, "demo-token").ok());
    CHECK(api.last().field("params") == state.value().bellChoices[1].params);
    CHECK_FALSE(client.setBell("UCuAXFkgsw1L7xaCfnd5JJOw", BellLevel::Unknown, "demo-token").ok());
}

TEST_CASE("feedback: not interested, and the reasons YouTube asks for") {
    FakeApi api;
    api.answer("feedback", R"({"feedbackResponses":[{"isProcessed":true,"followUpDialog":{"dismissalFollowUpRenderer":{
        "dismissalReasonsPrompt":{"simpleText":"Tell us why"},"reasons":[{"dismissalReasonTextRenderer":{
        "text":{"simpleText":"I've already watched the video"},
        "feedback":{"feedbackEndpoint":{"feedbackToken":"reason-1"}}}}]}}}]})");
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto reply = client.sendFeedback("not-interested-1", "demo-token");
    REQUIRE(reply.ok());
    CHECK(reply.value().processed);
    CHECK(reply.value().prompt == "Tell us why");
    REQUIRE(reply.value().reasons.size() == 1);
    CHECK(reply.value().reasons[0].token == "reason-1");
    CHECK(api.last().endpoint == "feedback");
    CHECK(api.last().client == "TVHTML5");
    CHECK_FALSE(client.sendFeedback("", "demo-token").ok());
}

TEST_CASE("live chat: a message sent, with YouTube's parameters or our own") {
    FakeApi api;
    api.answer("live_chat/send_message", R"({"actions":[{"addChatItemAction":{"item":{}}}]})");
    api.answer("live_chat/get_live_chat", R"({"continuationContents":{"liveChatContinuation":{
        "continuations":[{"timedContinuationData":{"continuation":"next","timeoutMs":5000}}],
        "actionPanel":{"liveChatMessageInputRenderer":{
        "inputField":{"liveChatTextInputFieldRenderer":{"maxCharacterLimit":200}},
        "sendButton":{"buttonRenderer":{"serviceEndpoint":{"sendLiveChatMessageEndpoint":{"params":"send-1"}}}}}}}}})");
    const auto http = testHttp();
    const Client client(http, at(api), "en", "US");
    const auto page = client.liveChatSignedIn("chat", "demo-token");
    REQUIRE(page.ok());
    CHECK(page.value().sendParams == "send-1");
    CHECK(page.value().sendLimit == 200);
    CHECK(api.last().authorization == "Bearer demo-token");
    REQUIRE(client.sendChatMessage("YFgQSPyJMxw", "UCjLdcql-zKjeviGljM1RMHA", "hi", "demo-token").ok());
    CHECK(api.last().field("params") ==
          "Q2lrcUp3b1lWVU5xVEdSamNXd3Rla3RxWlhacFIyeHFUVEZTVFVoQkVndFpSbWRSVTFCNVNrMTRkeEFCR0FRJTNE");
    CHECK(api.last().body.find(R"("richMessage":{"textSegments":[{"text":"hi"}]})") != std::string::npos);
    CHECK(api.last().field("clientMessageId").size() == 36);
    REQUIRE(client.sendChatMessage("v", "c", "hi", "demo-token", "send-1").ok());
    CHECK(api.last().field("params") == "send-1");
    api.answer("live_chat/send_message", "{}");
    CHECK_FALSE(client.sendChatMessage("v", "c", "hi", "demo-token").ok());
}
