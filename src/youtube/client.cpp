#include "youtube/client.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <random>
#include <utility>

#include "core/json.hpp"
#include "core/log.hpp"
#include "net/url.hpp"
#include "youtube/parse.hpp"
#include "youtube/proto.hpp"

namespace playtube::youtube {

namespace json = core::json;

// One InnerTube client: its name and version, the extra context fields its app sends, and its User-Agent.
struct ClientProfile {
    const char* name;
    int id;
    const char* version;
    const char* userAgent;
    std::vector<std::pair<const char*, const char*>> context;
    int androidSdk = 0;
    bool muxedOnly = false;  // separate streams stop after about 5 MB without a PO token (IOS, ANDROID)
};

namespace {

const char* const kWebAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 "
    "Safari/537.36";
const char* const kVisionAgent =
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 "
    "Safari/605.1.15";
const char* const kVrAgent =
    "com.google.android.apps.youtube.vr.oculus/1.60.19 (Linux; U; Android 12L; eureka-user "
    "Build/SQ3A.220605.009.A1) gzip";
const char* const kIosAgent = "com.google.ios.youtube/20.10.4 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)";
const char* const kAndroidAgent = "com.google.android.youtube/20.10.38 (Linux; U; Android 11) gzip";
const char* const kTvAgent = "Mozilla/5.0 (ChromiumStylePlatform) Cobalt/Version";

const ClientProfile kWeb{"WEB", 1, "2.20250923.01.00", kWebAgent, {}};
const ClientProfile kTv{"TVHTML5", 7, "7.20250923.13.00", kTvAgent, {}};
const ClientProfile kVision{"VISIONOS", 101, "1.02", kVisionAgent,
                            {{"deviceMake", "Apple"}, {"deviceModel", "RealityDevice17,1"}, {"osName", "visionOS"},
                             {"osVersion", "26.5.23O471"}, {"userAgent", kVisionAgent}}};
const ClientProfile kVr{"ANDROID_VR", 28, "1.60.19", kVrAgent,
                        {{"deviceMake", "Oculus"}, {"deviceModel", "Quest 3"}, {"osName", "Android"},
                         {"osVersion", "12L"}, {"userAgent", kVrAgent}},
                        32};
const ClientProfile kIos{"IOS", 5, "20.10.4", kIosAgent,
                         {{"deviceMake", "Apple"}, {"deviceModel", "iPhone16,2"}, {"osName", "iPhone"},
                          {"osVersion", "18.3.2.22D82"}, {"userAgent", kIosAgent}},
                         0,
                         true};
const ClientProfile kAndroid{"ANDROID", 3, "20.10.38", kAndroidAgent,
                             {{"osName", "Android"}, {"osVersion", "11"}, {"userAgent", kAndroidAgent}},
                             30,
                             true};

// "Videos" and "Playlists" tabs of a channel
const char* const kChannelVideos = "EgZ2aWRlb3PyBgQKAjoA";
const char* const kChannelPlaylists = "EglwbGF5bGlzdHPyBgQKAkIA";
const char* const kChannelPosts = "EgVwb3N0c_IGBAoCSgA=";
const char* const kChannelHome = "EghmZWF0dXJlZPIGBAoCMgA=";
const char* const kChannelSearch = "EgZzZWFyY2jyBgQKAloA";
const char* const kTranscriptPanel = "PAmodern_transcript_view";
const char* const kChannelShorts = "EgZzaG9ydHPyBgUKA5oBAA==";
const char* const kChannelLives = "EgdzdHJlYW1z8gYECgJ6AA==";

core::Result<std::string> checked(core::Result<net::HttpResponse> response, const char* what) {
    if (!response.ok()) {
        return response.error();
    }
    const long status = response.value().status;
    if (status >= 200 && status < 300) {
        return std::move(response.value().body);
    }
    const std::string message = std::string(what) + ": HTTP " + std::to_string(status);
    if (status == 401 || status == 403) {
        return core::makeError(core::ErrorKind::Unauthorized, message, static_cast<int>(status));
    }
    if (status == 404) {
        return core::makeError(core::ErrorKind::NotFound, message, static_cast<int>(status));
    }
    return core::makeError(core::ErrorKind::Server, message, static_cast<int>(status));
}

template <typename T, typename Parser>
core::Result<T> parsed(const core::Result<std::string>& body, Parser parser) {
    if (!body.ok()) {
        return body.error();
    }
    return parser(body.value());
}

core::Error cancelled() { return core::makeError(core::ErrorKind::Cancelled, "cancelled"); }

}  // namespace

Client::Client(const net::HttpClient& http, Endpoints endpoints, std::string hl, std::string gl)
    : http_(http), endpoints_(std::move(endpoints)), hl_(std::move(hl)), gl_(std::move(gl)) {}

void Client::setLocale(std::string hl, std::string gl) {
    std::lock_guard<std::mutex> lock(mutex_);
    hl_ = std::move(hl);
    gl_ = std::move(gl);
    kept_.clear();  // titles in the language before
}

std::pair<std::string, std::string> Client::locale() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return {hl_, gl_};
}

core::Result<std::string> Client::post(const ClientProfile& profile, const char* endpoint, const Fields& fields,
                                       const std::string& accessToken, const core::CancelToken& cancel,
                                       const Fields& json) const {
    if (cancel.cancelled()) {
        return cancelled();
    }
    const bool player = std::string(endpoint) == "player";
    const std::string visitor = player ? visitorData(cancel) : std::string();
    json::Writer body;
    body.object().key("context").object().key("client").object();
    body.key("clientName").value(profile.name).key("clientVersion").value(profile.version);
    const auto [hl, gl] = locale();
    body.key("hl").value(hl).key("gl").value(gl);
    for (const auto& field : profile.context) {
        body.key(field.first).value(field.second);
    }
    if (profile.androidSdk > 0) {
        body.key("androidSdkVersion").value(profile.androidSdk);
    }
    if (!visitor.empty()) {
        body.key("visitorData").value(visitor);
    }
    body.end().end();  // client, context
    for (const auto& field : fields) {
        body.key(field.first).value(field.second);
    }
    for (const auto& field : json) {
        body.key(field.first).raw(field.second);
    }
    body.end();

    net::HttpRequest request;
    request.method = "POST";
    request.url = endpoints_.youtube + "/youtubei/v1/" + endpoint + "?prettyPrint=false";
    request.body = body.str();
    request.maxBodyBytes = kMaxReplyBytes;
    request.headers = {{"Content-Type", "application/json"},
                       {"User-Agent", profile.userAgent},
                       {"X-YouTube-Client-Name", std::to_string(profile.id)},
                       {"X-YouTube-Client-Version", profile.version},
                       {"Origin", "https://www.youtube.com"}};
    if (!visitor.empty()) {
        request.headers.emplace_back("X-Goog-Visitor-Id", visitor);
    }
    if (!accessToken.empty()) {
        request.headers.emplace_back("Authorization", "Bearer " + accessToken);
    }
    return checked(http_.send(request, {}, cancel), endpoint);
}

core::Result<std::string> Client::get(const std::string& url, const std::string& userAgent,
                                      const core::CancelToken& cancel) const {
    if (cancel.cancelled()) {
        return cancelled();
    }
    net::HttpRequest request;
    request.url = url;
    request.maxBodyBytes = kMaxReplyBytes;
    request.headers = {{"User-Agent", userAgent}};
    return checked(http_.send(request, {}, cancel), "request");
}

std::string Client::visitorData(const core::CancelToken& cancel) const {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!visitor_.empty()) {
            return visitor_;
        }
    }
    net::HttpRequest request;
    request.url = endpoints_.youtube + "/sw.js_data";
    request.maxBodyBytes = kMaxReplyBytes;
    request.headers = {{"User-Agent", kWebAgent}, {"Cookie", "SOCS=CAI"}};
    const auto body = checked(http_.send(request, {}, cancel), "sw.js_data");
    const std::string visitor = body.ok() ? parseVisitorData(body.value()) : std::string();
    if (visitor.empty()) {
        PF_LOG_WARN("youtube: no visitor id");
        return {};
    }
    std::lock_guard<std::mutex> lock(mutex_);
    visitor_ = visitor;
    return visitor_;
}

// The first kilobyte of a stream answers: the stream will play (YouTube refuses some with 403).
bool Client::reachable(const std::string& url, const std::string& userAgent, const core::CancelToken& cancel,
                       bool& refused) const {
    // A stream that needs a PO token answers its first bytes and refuses a range further on (mpv opens it with
    // "Range: bytes=0-"): one byte at 80 % of its length (the address carries it as `clen`) tells.
    long long length = 0;
    const std::size_t clen = url.find("clen=");
    if (clen != std::string::npos && clen > 0 && (url[clen - 1] == '?' || url[clen - 1] == '&')) {
        length = std::atoll(url.c_str() + clen + 5);
    }
    const long long at = length > 0 ? length / 10 * 8 : 0;
    net::HttpRequest request;
    request.url = url;
    request.maxBodyBytes = 64 * 1024;
    request.timeoutMs = 15000;
    request.headers = {{"User-Agent", userAgent},
                       {"Range", "bytes=" + std::to_string(at) + "-" + std::to_string(length > 0 ? at : 1023)}};
    const auto response = http_.send(request, {}, cancel);
    const bool ok = response.ok() && response.value().status >= 200 && response.value().status < 300;
    if (!ok) {
        PF_LOG_DEBUG("youtube: probe at %lld: %s", at,
                     response.ok() ? ("HTTP " + std::to_string(response.value().status)).c_str()
                                   : response.error().message.c_str());
        if (response.ok()) {
            std::size_t made = url.find("&ip=");
            if (made == std::string::npos) {
                made = url.find("?ip=");
            }
            std::string madeFor;
            if (made != std::string::npos) {
                madeFor = url.substr(made + 4, url.find('&', made + 4) - made - 4);
            }
            const bool madeForV6 = madeFor.find(':') != std::string::npos || madeFor.find("%3A") != std::string::npos ||
                                   madeFor.find("%3a") != std::string::npos;
            const bool fetchedOverV6 = response.value().remoteAddress.find(':') != std::string::npos;
            PF_LOG_INFO("youtube: file refused: HTTP %ld, address made for IPv%d, fetched over IPv%d",
                        response.value().status, madeFor.empty() ? 0 : madeForV6 ? 6 : 4, fetchedOverV6 ? 6 : 4);
        }
    }
    refused = response.ok() && (response.value().status == 403 || response.value().status == 410);
    return ok;
}

core::Result<VideoPage> Client::search(const std::string& query, const core::CancelToken& cancel,
                                       const std::string& params) const {
    if (params.empty()) {
        return parsed<VideoPage>(post(kWeb, "search", {{"query", query}}, {}, cancel), parseSearch);
    }
    return parsed<VideoPage>(post(kWeb, "search", {{"query", query}, {"params", params}}, {}, cancel), parseSearch);
}

core::Result<VideoPage> Client::searchMore(const std::string& continuation, const core::CancelToken& cancel) const {
    return parsed<VideoPage>(post(kWeb, "search", {{"continuation", continuation}}, {}, cancel),
                             parseSearch);
}

core::Result<std::vector<std::string>> Client::suggestions(const std::string& text,
                                                           const core::CancelToken& cancel) const {
    const std::string url = endpoints_.suggest + "/complete/search?client=youtube-lr&ds=yt&xhr=t&oe=utf-8&hl=" +
                            net::urlEncode(locale().first) + "&gl=" + net::urlEncode(locale().second) + "&q=" + net::urlEncode(text);
    return parsed<std::vector<std::string>>(get(url, kWebAgent, cancel), parseSuggestions);
}

core::Result<ChannelPage> Client::channel(const std::string& channelId, const core::CancelToken& cancel) const {
    auto page = parsed<ChannelPage>(
        post(kWeb, "browse", {{"browseId", channelId}, {"params", kChannelVideos}}, {}, cancel),
        parseChannel);
    if (page.ok()) {
        page.value().channel.id = channelId;
    }
    return page;
}

core::Result<std::vector<FeedVideo>> Client::channelFeed(const std::string& channelId,
                                                         const core::CancelToken& cancel) const {
    for (const char c : channelId) {  // an id only: it goes into the address
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return core::makeError(core::ErrorKind::BadResponse, "channel feed: not a channel id");
        }
    }
    auto reply = get(endpoints_.youtube + "/feeds/videos.xml?channel_id=" + channelId, kWebAgent, cancel);
    if (!reply.ok()) {
        return reply.error();
    }
    return parseChannelFeed(reply.value());
}

core::Result<VideoPage> Client::channelTab(const std::string& channelId, ChannelTab tab,
                                           const core::CancelToken& cancel) const {
    const char* params = tab == ChannelTab::Shorts ? kChannelShorts : tab == ChannelTab::Lives ? kChannelLives : kChannelVideos;
    auto page = parsed<ChannelPage>(post(kWeb, "browse", {{"browseId", channelId}, {"params", params}}, {}, cancel),
                                    parseChannel);
    if (!page.ok()) {
        return page.error();
    }
    return std::move(page.value().videos);
}

core::Result<VideoPage> Client::channelMore(const std::string& continuation, const core::CancelToken& cancel) const {
    return parsed<VideoPage>(post(kWeb, "browse", {{"continuation", continuation}}, {}, cancel),
                             parseChannelMore);
}

core::Result<NextReply> Client::next(const std::string& videoId, const core::CancelToken& cancel) const {
    return parsed<NextReply>(post(kWeb, "next", {{"videoId", videoId}}, {}, cancel), parseNext);
}

core::Result<CommentPage> Client::comments(const std::string& continuation, const core::CancelToken& cancel) const {
    return parsed<CommentPage>(post(kWeb, "next", {{"continuation", continuation}}, {}, cancel), parseComments);
}

core::Result<CommentPage> Client::commentsSignedIn(const std::string& continuation, const std::string& accessToken,
                                                   const core::CancelToken& cancel) const {
    return parsed<CommentPage>(post(kTv, "next", {{"continuation", continuation}}, accessToken, cancel),
                               parseComments);
}

core::Result<TileMenu> Client::tileMenu(const Video& tile, const std::string& accessToken,
                                        const core::CancelToken& cancel) const {
    if (tile.menuPanelId.empty() || tile.menuPanelParams.empty()) {
        return TileMenu{tile.feedbackNotInterested, tile.feedbackDontRecommend, tile.feedbackRemove, tile.channelId,
                        tile.setVideoId};
    }
    return parsed<TileMenu>(post(kTv, "get_panel", {{"panelId", tile.menuPanelId}, {"params", tile.menuPanelParams}},
                                 accessToken, cancel),
                            parseTileMenu);
}

core::Result<VideoPage> Client::channelPlaylists(const std::string& channelId, const core::CancelToken& cancel) const {
    return parsed<VideoPage>(
        post(kWeb, "browse", {{"browseId", channelId}, {"params", kChannelPlaylists}}, {}, cancel),
        parseChannelPlaylists);
}

core::Result<VideoPage> Client::channelPlaylistsMore(const std::string& continuation,
                                                     const core::CancelToken& cancel) const {
    return parsed<VideoPage>(post(kWeb, "browse", {{"continuation", continuation}}, {}, cancel),
                             parseChannelPlaylists);
}

core::Result<VideoPage> Client::playlist(const std::string& playlistId, const std::string& accessToken,
                                         const core::CancelToken& cancel) const {
    return parsed<VideoPage>(post(kTv, "browse", {{"browseId", "VL" + playlistId}}, accessToken, cancel),
                             parseTiles);
}

std::optional<Streams> Client::fromClients(const std::string& videoId, const Chooser& choose, const core::CancelToken& cancel,
                                           std::optional<std::string>& reason,
                                           std::optional<core::Error>& failure, bool& setback,
                                           bool& blocked, bool& ageGate,
                                           std::vector<const ClientProfile*>& filesRefused,
                                           bool& probeFailed) const {
    setback = false;
    probeFailed = false;
    // Clients the bot check refused a moment ago are left alone; when all are, the first is asked alone (its
    // answer tells whether the block lifted)
    std::vector<const ClientProfile*> profiles;
    for (const ClientProfile* profile : {&kVision, &kVr, &kIos, &kAndroid}) {
        if (!resting(profile)) {
            profiles.push_back(profile);
        }
    }
    if (profiles.empty()) {
        profiles.push_back(&kVision);
    }
    filesRefused.clear();
    std::string botWords;  // the bot check's words in this call: another client refused in them is refused by it
    for (const ClientProfile* profile : profiles) {
        auto reply =
            parsed<PlayerReply>(post(*profile, "player", {{"videoId", videoId}}, {}, cancel), parsePlayer);
        if (cancel.cancelled()) {
            return std::nullopt;
        }
        if (!reply.ok()) {
            PF_LOG_INFO("youtube: %s player: %s", profile->name, reply.error().message.c_str());
            failure = reply.error();
            setback = true;
            continue;
        }
        if (!reply.value().playable) {
            PF_LOG_INFO("youtube: %s refused: %s", profile->name, reply.value().reason.c_str());
            setback = true;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                // (the mobile clients' refusals have another shape than the one parsePlayer knows)
                const bool bot = reply.value().botCheck ||
                                 (!botWords.empty() && reply.value().reason == botWords);
                if (bot) {
                    botWords = reply.value().reason;
                    botWords_ = botWords;
                    restUntil_[profile] = now() + kClientRest;
                    blocked = true;
                } else {
                    restUntil_.erase(profile);
                }
            }
            if (!reason || reason->empty()) {
                reason = reply.value().reason;  // the first words YouTube gave
            }
            if (reply.value().ageGate) {  // every client answers the same (checked 2026-12-02): no use asking on
                ageGate = true;
                setback = false;
                return std::nullopt;
            }
            continue;
        }
        auto chosen = profile->muxedOnly && !reply.value().live ? muxedStreams(reply.value())
                                                                 : choose(reply.value());
        bool filesFellBack = false;
        bool refused = false;  // the last file probed answered a refusal (not a network failure)
        if (chosen && !chosen->video.empty() &&
            (!reachable(chosen->video, profile->userAgent, cancel, refused) ||
             (!chosen->audio.empty() && !reachable(chosen->audio, profile->userAgent, cancel, refused)))) {
            const bool wasMuxed = chosen->audio.empty();
            filesFellBack = true;
            chosen.reset();
            setback = true;
            probeFailed = probeFailed || !refused;
            if (!wasMuxed) {
                PF_LOG_INFO("youtube: %s streams refused, trying its 360p", profile->name);
                chosen = muxedStreams(reply.value());
                if (chosen && !reachable(chosen->video, profile->userAgent, cancel, refused)) {
                    chosen.reset();
                    probeFailed = probeFailed || !refused;
                }
            }
            if (!chosen) {
                if (refused) {
                    filesRefused.push_back(profile);
                }
                continue;
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            restUntil_.erase(profile);  // it answered: the bot check let it through
        }
        if (chosen) {
            chosen->userAgent = profile->userAgent;
            chosen->client = profile->name;
            if (!profile->muxedOnly && !filesFellBack) {
                keepReply(videoId, *profile, std::move(reply.value()), *chosen);
            }
            return chosen;
        }
        PF_LOG_INFO("youtube: %s gave nothing to play", profile->name);
    }
    return std::nullopt;
}

// Whether the addresses still work long enough to start a video with them.
static bool lasting(const Streams& streams) {
    const std::int64_t expiry = expiresAt(streams);
    const auto margin = std::chrono::duration_cast<std::chrono::seconds>(Client::kKeptReplyMargin).count();
    return expiry > 0 && static_cast<std::int64_t>(std::time(nullptr)) < expiry - margin;
}

void Client::keepReply(const std::string& videoId, const ClientProfile& profile, PlayerReply reply,
                       const Streams& chosen) const {
    if (chosen.live || chosen.video.empty() || chosen.audio.empty() || !lasting(chosen)) {
        return;  // a live moves on, a 360p alone may be a setback, and some addresses do not say when they end
    }
    std::lock_guard<std::mutex> lock(mutex_);
    dropKept(videoId);
    if (kept_.size() >= kKeptReplies) {
        kept_.erase(kept_.begin());
    }
    kept_.push_back({videoId, &profile, std::move(reply), now()});
}

void Client::forgetStreams(const std::string& videoId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    dropKept(videoId);
}

void Client::dropKept(const std::string& videoId) const {
    kept_.erase(std::remove_if(kept_.begin(), kept_.end(), [&](const KeptReply& k) { return k.videoId == videoId; }),
                kept_.end());
}

std::optional<Streams> Client::keptStreams(const std::string& videoId, const Chooser& choose,
                                           const core::CancelToken& cancel) const {
    std::optional<KeptReply> kept;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = std::find_if(kept_.begin(), kept_.end(),
                                        [&](const KeptReply& k) { return k.videoId == videoId; });
        if (found != kept_.end() && now() - found->at < kKeptReply) {
            kept = *found;
        }
    }
    if (!kept) {
        return std::nullopt;
    }
    auto chosen = choose(kept->reply);
    if (!chosen || chosen->audio.empty() || !lasting(*chosen)) {
        return std::nullopt;
    }
    // probed as new ones are: the console's address may have changed since (they only answer to the one that asked)
    bool refused = false;
    if (!reachable(chosen->video, kept->profile->userAgent, cancel, refused) ||
        !reachable(chosen->audio, kept->profile->userAgent, cancel, refused)) {
        forgetStreams(videoId);
        return std::nullopt;
    }
    chosen->userAgent = kept->profile->userAgent;
    chosen->client = kept->profile->name;
    return chosen;
}

void Client::forgetBlocks() const {
    std::lock_guard<std::mutex> lock(mutex_);
    restUntil_.clear();
    visitorRestUntil_ = Time{};
    visitor_.clear();
}

bool Client::resting(const ClientProfile* profile) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = restUntil_.find(profile);
    return found != restUntil_.end() && now() < found->second;
}

core::Result<Streams> Client::streams(const std::string& videoId, int maxHeight, const std::string& invidious,
                                      const core::CancelToken& cancel) const {
    return streamsBy(
        videoId, [maxHeight](const PlayerReply& reply) { return chooseStreams(reply, maxHeight); }, maxHeight,
        invidious, cancel);
}

core::Result<Streams> Client::streams(const std::string& videoId, const StreamPreference& preference,
                                      const std::string& invidious, const core::CancelToken& cancel) const {
    return streamsBy(
        videoId, [&preference](const PlayerReply& reply) { return chooseStreams(reply, preference); },
        preference.maxHeight, invidious, cancel);
}

core::Result<Streams> Client::streamsBy(const std::string& videoId, const Chooser& choose, int maxHeight,
                                        const std::string& invidious, const core::CancelToken& cancel) const {
    if (auto kept = keptStreams(videoId, choose, cancel)) {
        PF_LOG_INFO("youtube: %s: the addresses asked before are used again", videoId.c_str());
        return std::move(*kept);
    }
    if (cancel.cancelled()) {
        return cancelled();
    }
    std::optional<std::string> reason;  // set when a client refused (YouTube may give no words)
    std::optional<core::Error> failure;
    bool setback = false;
    bool blocked = false;  // a client was refused by the bot check
    bool ageGate = false;  // the video is age-restricted
    bool blockedBefore = false;  // the bot check refused a client a moment ago
    for (const ClientProfile* profile : {&kVision, &kVr, &kIos, &kAndroid}) {
        blockedBefore = blockedBefore || resting(profile);
    }
    std::vector<const ClientProfile*> filesRefused;  // clients that gave addresses, whose files were refused
    bool probeFailed = false;
    auto chosen = fromClients(videoId, choose, cancel, reason, failure, setback, blocked, ageGate, filesRefused,
                              probeFailed);
    if (!chosen && !reason && blockedBefore && !filesRefused.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        reason = botWords_;  // refused without words of its own: the block's
    }
    // YouTube stops honouring a visitor id after some hours: the clients' HD files are refused and some clients
    // refused ("not a robot"); only a muxed 360p may still come. A new id brings the quality back.
    const bool fellBack = chosen && setback && !chosen->live && chosen->audio.empty() && chosen->height < maxHeight;
    bool visitorRested = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        visitorRested = now() >= visitorRestUntil_;
    }
    if (visitorRested && !ageGate && !cancel.cancelled() && ((!chosen && reason) || fellBack)) {
        if (chosen) {
            PF_LOG_INFO("youtube: %dp only, trying a new visitor id", chosen->height);
        } else {
            PF_LOG_INFO("youtube: every client refused, trying a new visitor id");
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            visitor_.clear();
        }
        std::optional<std::string> againReason;
        std::optional<core::Error> againFailure;
        auto again = fromClients(videoId, choose, cancel, againReason, againFailure, setback, blocked, ageGate,
                                 filesRefused, probeFailed);
        if (again && (!chosen || again->height > chosen->height || !again->audio.empty())) {
            chosen = std::move(again);
        } else {
            std::lock_guard<std::mutex> lock(mutex_);
            visitorRestUntil_ = now() + kVisitorRest;  // the id was not the cause: no new one for a while
        }
        if (!chosen) {
            reason = againReason;
            failure = againFailure;
        }
    }
    // Nothing plays during a block: the clients whose files are refused rest like those refused in words. Only now:
    // a new visitor id may have brought them back.
    if (!chosen && !ageGate && !cancel.cancelled() && (blocked || blockedBefore) && !filesRefused.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const ClientProfile* profile : filesRefused) {
            restUntil_[profile] = now() + kClientRest;
        }
        blocked = true;
        if (!reason) {
            reason = botWords_;
        }
    }
    // Nothing to play and nothing said during a block: the block is the likely cause. The clients that gave nothing do
    // not rest: they may well play the next video.
    if (!chosen && !ageGate && (blocked || blockedBefore) && !reason && !failure && !probeFailed) {
        std::lock_guard<std::mutex> lock(mutex_);
        blocked = true;
        reason = botWords_;
    }
    if (chosen) {
        return std::move(*chosen);
    }
    if (!invidious.empty() && !cancel.cancelled()) {
        const auto reply = parsed<PlayerReply>(
            get(invidious + "/api/v1/videos/" + net::urlEncode(videoId) + "?local=true", kWebAgent, cancel),
            [&](const std::string& body) { return parseInvidious(body, invidious); });
        if (reply.ok()) {
            if (auto fromInvidious = choose(reply.value())) {
                fromInvidious->userAgent = kWebAgent;
                fromInvidious->client = "Invidious";
                return std::move(*fromInvidious);
            }
        } else {
            PF_LOG_INFO("youtube: Invidious: %s", reply.error().message.c_str());
        }
    }
    if (cancel.cancelled()) {
        return cancelled();
    }
    if (reason) {
        // YouTube's own words, maybe none
        return core::makeError(ageGate   ? core::ErrorKind::AgeRestricted
                               : blocked ? core::ErrorKind::Blocked
                                         : core::ErrorKind::Server,
                               *reason);
    }
    if (failure) {
        return *failure;  // no client answered: the network, not YouTube
    }
    return core::makeError(core::ErrorKind::BadResponse, "no playable stream");
}

core::Result<std::vector<Segment>> Client::segments(const std::string& videoId,
                                                    const std::vector<std::string>& categories,
                                                    const core::CancelToken& cancel) const {
    json::Writer list;
    list.array();
    for (const std::string& category : categories) {
        list.value(category);
    }
    list.end();
    const auto body = get(endpoints_.sponsor + "/api/skipSegments?videoID=" + net::urlEncode(videoId) +
                              "&categories=" + net::urlEncode(list.str()),
                          kWebAgent, cancel);
    if (!body.ok() && body.error().kind == core::ErrorKind::NotFound) {
        return std::vector<Segment>{};  // SponsorBlock's way of saying "none"
    }
    return parsed<std::vector<Segment>>(body, parseSegments);
}

core::Result<Branding> Client::branding(const std::string& videoId, const core::CancelToken& cancel) const {
    return parsed<Branding>(get(endpoints_.dearrow + "/api/branding?videoID=" + net::urlEncode(videoId), kWebAgent,
                                cancel),
                            parseBranding);
}

std::string Client::brandingThumbnail(const std::string& videoId, double time) const {
    // DeArrow keeps its pictures under the time exactly as its API wrote it (JavaScript's shortest form, the
    // fewest digits that give the number back): a rounded time is not found and the server must make the
    // picture again, which it refuses when busy (204).
    char seconds[48] = "0";
    if (std::isfinite(time) && time > 0) {
        bool exact = false;
        for (int digits = 1; digits <= 17 && !exact; ++digits) {
            std::snprintf(seconds, sizeof(seconds), "%.*g", digits, time);
            exact = std::strchr(seconds, 'e') == nullptr && std::strtod(seconds, nullptr) == time;
        }
        if (!exact) {
            std::snprintf(seconds, sizeof(seconds), "%.6f", time);
        }
    }
    return endpoints_.dearrowThumbnails + "/api/v1/getThumbnail?videoID=" + net::urlEncode(videoId) +
           "&time=" + seconds;
}

core::Result<Votes> Client::votes(const std::string& videoId, const core::CancelToken& cancel) const {
    return parsed<Votes>(get(endpoints_.dislikes + "/votes?videoId=" + net::urlEncode(videoId), kWebAgent, cancel),
                         parseVotes);
}

core::Result<VideoPage> Client::feed(const std::string& browseId, const std::string& accessToken,
                                     const core::CancelToken& cancel) const {
    return parsed<VideoPage>(post(kTv, "browse", {{"browseId", browseId}}, accessToken, cancel),
                             parseTiles);
}

core::Result<std::vector<Channel>> Client::subscribedChannels(const std::string& accessToken,
                                                              const core::CancelToken& cancel) const {
    return parsed<std::vector<Channel>>(post(kTv, "browse", {{"browseId", "FEchannels"}}, accessToken, cancel),
                                        parseChannelTiles);
}

core::Result<std::string> Client::browseRaw(const std::string& browseId, const std::string& accessToken,
                                            const core::CancelToken& cancel) const {
    return post(kTv, "browse", {{"browseId", browseId}}, accessToken, cancel);
}

core::Result<VideoPage> Client::feedMore(const std::string& continuation, const std::string& accessToken,
                                         const core::CancelToken& cancel) const {
    return parsed<VideoPage>(
        post(kTv, "browse", {{"continuation", continuation}}, accessToken, cancel), parseTiles);
}

core::Result<PlaybackTracking> Client::playbackTracking(const std::string& videoId, const std::string& accessToken,
                                                        const std::string& nonce,
                                                        const core::CancelToken& cancel) const {
    const std::string playback =
        R"({"contentPlaybackContext":{"signatureTimestamp":)" + std::to_string(kTvSignatureTimestamp) + "}}";
    return parsed<PlaybackTracking>(post(kTv, "player", {{"videoId", videoId}, {"cpn", nonce}}, accessToken, cancel,
                                         {{"playbackContext", playback}}),
                                    parsePlaybackTracking);
}

core::Result<core::Unit> Client::report(const std::string& url, const std::string& accessToken,
                                        const core::CancelToken& cancel) const {
    const auto startsWith = [&url](const std::string& prefix) { return url.compare(0, prefix.size(), prefix) == 0; };
    if (!startsWith(endpoints_.stats + "/api/stats/") && !startsWith(endpoints_.youtube + "/api/stats/")) {
        return core::makeError(core::ErrorKind::BadResponse, "report: not YouTube's reporting address");
    }
    if (cancel.cancelled()) {
        return cancelled();
    }
    net::HttpRequest request;
    request.url = url;
    request.maxBodyBytes = 64 * 1024;
    request.headers = {{"User-Agent", kTvAgent}, {"Authorization", "Bearer " + accessToken}};
    const auto body = checked(http_.send(request, {}, cancel), "report");
    if (!body.ok()) {
        return body.error();
    }
    return core::Unit{};
}

core::Result<ChatPage> Client::liveChat(const std::string& continuation, const core::CancelToken& cancel) const {
    return parsed<ChatPage>(post(kWeb, "live_chat/get_live_chat", {{"continuation", continuation}}, "", cancel),
                            parseLiveChat);
}

core::Result<VideoState> Client::videoState(const std::string& videoId, const std::string& accessToken,
                                            const core::CancelToken& cancel) const {
    return parsed<VideoState>(post(kTv, "next", {{"videoId", videoId}}, accessToken, cancel), parseVideoState);
}

core::Result<core::Unit> Client::rate(const std::string& videoId, Rating rating, const std::string& accessToken,
                                      const core::CancelToken& cancel) const {
    const char* endpoint = rating == Rating::Like      ? "like/like"
                           : rating == Rating::Dislike ? "like/dislike"
                                                       : "like/removelike";
    json::Writer target;
    target.object().key("videoId").value(videoId).end();
    const auto body = post(kTv, endpoint, {}, accessToken, cancel, {{"target", target.str()}});
    if (!body.ok()) {
        return body.error();
    }
    return core::Unit{};
}

core::Result<core::Unit> Client::setSubscribed(const std::string& channelId, bool subscribed,
                                               const std::string& accessToken, const core::CancelToken& cancel) const {
    json::Writer ids;
    ids.array().value(channelId).end();
    const auto body = post(kTv, subscribed ? "subscription/subscribe" : "subscription/unsubscribe", {}, accessToken,
                           cancel, {{"channelIds", ids.str()}});
    if (!body.ok()) {
        return body.error();
    }
    return core::Unit{};
}

core::Result<std::vector<PlaylistChoice>> Client::playlistChoices(const std::string& videoId,
                                                                  const std::string& accessToken,
                                                                  const core::CancelToken& cancel) const {
    json::Writer ids;
    ids.array().value(videoId).end();
    return parsed<std::vector<PlaylistChoice>>(
        post(kTv, "playlist/get_add_to_playlist", {}, accessToken, cancel, {{"videoIds", ids.str()}}),
        parseAddToPlaylist);
}

core::Result<core::Unit> Client::addToPlaylist(const std::string& playlistId, const std::string& videoId,
                                               const std::string& accessToken, const core::CancelToken& cancel) const {
    json::Writer action;
    action.array().object().key("addedVideoId").value(videoId).key("action").value("ACTION_ADD_VIDEO").end().end();
    const auto body = post(kTv, "browse/edit_playlist", {{"playlistId", playlistId}}, accessToken, cancel,
                           {{"actions", action.str()}});
    if (!body.ok()) {
        return body.error();
    }
    const auto doc = json::Document::parse(body.value());
    if (!doc || json::string(doc->root(), "status") != "STATUS_SUCCEEDED") {
        return core::makeError(core::ErrorKind::BadResponse, "edit_playlist: not added");
    }
    return core::Unit{};
}

core::Result<std::string> Client::accountName(const std::string& accessToken, const core::CancelToken& cancel) const {
    const auto body = post(kTv, "account/accounts_list", {}, accessToken, cancel);
    if (!body.ok()) {
        return body.error();
    }
    std::string name = parseAccountName(body.value());
    if (name.empty()) {
        return core::makeError(core::ErrorKind::BadResponse, "accounts_list: no name");
    }
    return name;
}

core::Result<ChannelHome> Client::channelHome(const std::string& channelId, const core::CancelToken& cancel) const {
    auto home = parsed<ChannelHome>(
        post(kWeb, "browse", {{"browseId", channelId}, {"params", kChannelHome}}, {}, cancel), parseChannelHome);
    if (home.ok()) {
        home.value().channel.id = channelId;
        for (Video& video : home.value().featured) {
            video.channelId = channelId;
        }
    }
    return home;
}

core::Result<ChannelAbout> Client::channelAbout(const std::string& aboutContinuation,
                                                const core::CancelToken& cancel) const {
    return parsed<ChannelAbout>(post(kWeb, "browse", {{"continuation", aboutContinuation}}, {}, cancel),
                                parseChannelAbout);
}

core::Result<PostPage> Client::channelPosts(const std::string& channelId, const core::CancelToken& cancel) const {
    return parsed<PostPage>(post(kWeb, "browse", {{"browseId", channelId}, {"params", kChannelPosts}}, {}, cancel),
                            parsePosts);
}

core::Result<PostPage> Client::channelPostsMore(const std::string& continuation,
                                                const core::CancelToken& cancel) const {
    return parsed<PostPage>(post(kWeb, "browse", {{"continuation", continuation}}, {}, cancel), parsePosts);
}

core::Result<PostDetail> Client::postDetail(const std::string& detailParams, const core::CancelToken& cancel) const {
    return parsed<PostDetail>(
        post(kWeb, "browse", {{"browseId", "FEpost_detail"}, {"params", detailParams}}, {}, cancel), parsePostDetail);
}

core::Result<CommentPage> Client::postComments(const std::string& continuation,
                                               const core::CancelToken& cancel) const {
    return parsed<CommentPage>(post(kWeb, "browse", {{"continuation", continuation}}, {}, cancel), parseComments);
}

core::Result<VideoPage> Client::channelSearch(const std::string& channelId, const std::string& query,
                                              const core::CancelToken& cancel) const {
    return parsed<VideoPage>(
        post(kWeb, "browse", {{"browseId", channelId}, {"params", kChannelSearch}, {"query", query}}, {}, cancel),
        parseItems);
}

core::Result<VideoPage> Client::channelSearchMore(const std::string& continuation,
                                                  const core::CancelToken& cancel) const {
    return parsed<VideoPage>(post(kWeb, "browse", {{"continuation", continuation}}, {}, cancel), parseItems);
}

core::Result<std::vector<TranscriptLine>> Client::transcript(const std::string& videoId,
                                                             const core::CancelToken& cancel) const {
    const std::string params =
        proto::params(proto::Message().message(149, proto::Message().text(1, videoId).number(3, 2)));
    return parsed<std::vector<TranscriptLine>>(
        post(kWeb, "get_panel", {{"panelId", kTranscriptPanel}, {"params", params}}, {}, cancel),
        parseTranscriptPanel);
}

core::Result<std::vector<TranscriptLine>> Client::transcript(const CaptionTrack& track, const std::string& userAgent,
                                                             const core::CancelToken& cancel) const {
    std::string url = track.url;
    const std::size_t at = url.find("&fmt=");
    if (at != std::string::npos) {
        const std::size_t end = url.find('&', at + 1);
        url.erase(at, end == std::string::npos ? std::string::npos : end - at);
    }
    return parsed<std::vector<TranscriptLine>>(get(url + "&fmt=json3", userAgent, cancel), parseTimedText);
}

core::Result<VideoPage> Client::relatedMore(const std::string& continuation, const core::CancelToken& cancel) const {
    return parsed<VideoPage>(post(kWeb, "next", {{"continuation", continuation}}, {}, cancel), parseRelatedMore);
}

core::Result<ExplorePage> Client::explore(ExploreTopic topic, const core::CancelToken& cancel) const {
    const char* id = "UC4R8DWoMoI7CAwX8_LjQHig";
    switch (topic) {
        case ExploreTopic::Music: id = "UC-9-kyTW8ZkZNDHQJ6FgpwQ"; break;
        case ExploreTopic::Gaming: id = "UCOpNcN46UbXVtpKMrmU4Abg"; break;
        case ExploreTopic::News: id = "UCYfdidRxbB8Qhf0Nx7ioOYw"; break;
        case ExploreTopic::Live: break;
        case ExploreTopic::Sports: id = "UCEgdi0XIXXZ-qJOFPf4JSKw"; break;
        case ExploreTopic::Learning: id = "UCtFRv9O2AHqOZjjynzrv-xg"; break;
        case ExploreTopic::Fashion: id = "UCrpQ4p1Ql_hG8rKXIKM1MOQ"; break;
        case ExploreTopic::Courses: id = "FEcourses_destination"; break;
    }
    return explorePage(id, {}, cancel);
}

core::Result<ExplorePage> Client::explorePage(const std::string& browseId, const std::string& params,
                                              const core::CancelToken& cancel) const {
    Fields fields{{"browseId", browseId}};
    if (!params.empty()) {
        fields.emplace_back("params", params);
    }
    return parsed<ExplorePage>(post(kWeb, "browse", fields, {}, cancel), parseExplore);
}

core::Result<HashtagPage> Client::hashtag(const std::string& tag, const core::CancelToken& cancel) const {
    const std::string name = !tag.empty() && tag[0] == '#' ? tag.substr(1) : tag;
    const std::string params =
        proto::params(proto::Message().message(93, proto::Message().text(1, name).number(3, 1)));
    return parsed<HashtagPage>(post(kWeb, "browse", {{"browseId", "FEhashtag"}, {"params", params}}, {}, cancel),
                               parseHashtag);
}

core::Result<VideoPage> Client::hashtagMore(const std::string& continuation, const core::CancelToken& cancel) const {
    return parsed<VideoPage>(post(kWeb, "browse", {{"continuation", continuation}}, {}, cancel), parseItems);
}

core::Result<Mix> Client::mix(const std::string& videoId, const std::string& mixId, int index,
                              const core::CancelToken& cancel) const {
    Fields extra;
    if (index > 0) {
        extra.emplace_back("playlistIndex", std::to_string(index));
    }
    return parsed<Mix>(post(kWeb, "next",
                            {{"videoId", videoId}, {"playlistId", mixId.empty() ? "RD" + videoId : mixId}}, {}, cancel,
                            extra),
                       parseMix);
}

namespace {

std::string list(const std::string& value) {
    json::Writer writer;
    writer.array().value(value).end();
    return writer.str();
}

const char* privacyName(Privacy privacy) {
    return privacy == Privacy::Public ? "PUBLIC" : privacy == Privacy::Unlisted ? "UNLISTED" : "PRIVATE";
}

core::Error notOffered(const char* what) {
    return core::makeError(core::ErrorKind::NotFound, std::string(what) + ": YouTube did not offer it");
}

std::string randomUuid() {
    static const char* const kHex = "0123456789abcdef";
    std::random_device device;
    std::string out;
    for (int i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            out += '-';
        } else if (i == 14) {
            out += '4';
        } else {
            const unsigned value = device() & 15u;
            out += kHex[i == 19 ? (value & 3u) | 8u : value];
        }
    }
    return out;
}

}  // namespace

core::Result<std::string> Client::act(const char* endpoint, const Fields& fields, const std::string& accessToken,
                                      const core::CancelToken& cancel, const Fields& json) const {
    if (accessToken.empty()) {
        return core::makeError(core::ErrorKind::Unauthorized, std::string(endpoint) + ": not signed in");
    }
    return post(kTv, endpoint, fields, accessToken, cancel, json);
}

core::Result<core::Unit> Client::done(const char* endpoint, const Fields& fields, const std::string& accessToken,
                                      const core::CancelToken& cancel, const Fields& json) const {
    return parsed<core::Unit>(act(endpoint, fields, accessToken, cancel, json), parseActionStatus);
}

core::Result<core::Unit> Client::postComment(const std::string& videoId, const std::string& text,
                                             const std::string& accessToken, const std::string& createParams,
                                             const core::CancelToken& cancel) const {
    const std::string params =
        !createParams.empty()
            ? createParams
            : proto::params(proto::Message().text(2, videoId).message(5, proto::Message()).number(10, 7));
    return done("comment/create_comment", {{"commentText", text}, {"createCommentParams", params}}, accessToken,
                cancel);
}

core::Result<core::Unit> Client::replyToComment(const std::string& videoId, const Comment& comment,
                                                const std::string& text, const std::string& accessToken,
                                                const core::CancelToken& cancel) const {
    const std::string params = !comment.replyParams.empty() ? comment.replyParams
                                                            : proto::params(proto::Message()
                                                                                .text(2, videoId)
                                                                                .text(4, comment.id)
                                                                                .message(5, proto::Message())
                                                                                .number(10, 7));
    return done("comment/create_comment_reply", {{"commentText", text}, {"createReplyParams", params}}, accessToken,
                cancel);
}

core::Result<core::Unit> Client::rateComment(const std::string& videoId, const Comment& comment, Rating rating,
                                             const std::string& accessToken, const core::CancelToken& cancel) const {
    std::string action;
    if (rating == Rating::None) {
        if (comment.rating == Rating::None) {
            return core::Unit{};
        }
        action = comment.rating == Rating::Like ? comment.unlikeAction : comment.undislikeAction;
        if (action.empty()) {
            return notOffered("comment rating");
        }
    } else {
        action = rating == Rating::Like ? comment.likeAction : comment.dislikeAction;
        if (action.empty()) {
            action = proto::params(proto::Message()
                                       .number(1, rating == Rating::Like ? 5 : 4)
                                       .number(2, 2)
                                       .text(3, comment.id)
                                       .text(5, videoId)
                                       .text(23, " "));
        }
    }
    return done("comment/perform_comment_action", {}, accessToken, cancel, {{"actions", list(action)}});
}

core::Result<core::Unit> Client::deleteComment(const Comment& comment, const std::string& accessToken,
                                               const core::CancelToken& cancel) const {
    if (comment.deleteAction.empty()) {
        return notOffered("comment deletion");
    }
    return done("comment/perform_comment_action", {}, accessToken, cancel, {{"actions", list(comment.deleteAction)}});
}

core::Result<std::string> Client::createPlaylist(const std::string& title, Privacy privacy,
                                                 const std::string& videoId, const std::string& accessToken,
                                                 const core::CancelToken& cancel) const {
    const Fields fields{{"title", title}, {"privacyStatus", privacyName(privacy)}};
    Fields videos;
    if (!videoId.empty()) {
        videos.emplace_back("videoIds", list(videoId));
    }
    auto body = act("playlist/create", fields, accessToken, cancel, videos);
    if (!body.ok() && body.error().httpStatus == 400) {
        body = post(kWeb, "playlist/create", fields, accessToken, cancel, videos);
    }
    return parsed<std::string>(body, parseCreatedPlaylist);
}

core::Result<core::Unit> Client::deletePlaylist(const std::string& playlistId, const std::string& accessToken,
                                                const core::CancelToken& cancel) const {
    auto body = act("playlist/delete", {{"playlistId", playlistId}}, accessToken, cancel);
    if (!body.ok() && body.error().httpStatus == 400) {
        body = post(kWeb, "playlist/delete", {{"playlistId", playlistId}}, accessToken, cancel);
    }
    return parsed<core::Unit>(body, parseActionStatus);
}

core::Result<core::Unit> Client::editPlaylist(const std::string& playlistId, const std::string& action,
                                              const std::string& accessToken, const core::CancelToken& cancel) const {
    const auto body =
        act("browse/edit_playlist", {{"playlistId", playlistId}}, accessToken, cancel, {{"actions", action}});
    if (!body.ok()) {
        return body.error();
    }
    const auto doc = json::Document::parse(body.value());
    if (!doc || json::string(doc->root(), "status") != "STATUS_SUCCEEDED") {
        return core::makeError(core::ErrorKind::BadResponse, "edit_playlist: not changed");
    }
    return core::Unit{};
}

core::Result<core::Unit> Client::renamePlaylist(const std::string& playlistId, const std::string& title,
                                                const std::string& accessToken,
                                                const core::CancelToken& cancel) const {
    json::Writer action;
    action.array().object().key("action").value("ACTION_SET_PLAYLIST_NAME").key("playlistName").value(title).end().end();
    return editPlaylist(playlistId, action.str(), accessToken, cancel);
}

core::Result<core::Unit> Client::setPlaylistPrivacy(const std::string& playlistId, Privacy privacy,
                                                    const std::string& accessToken,
                                                    const core::CancelToken& cancel) const {
    json::Writer action;
    action.array().object().key("action").value("ACTION_SET_PLAYLIST_PRIVACY");
    action.key("playlistPrivacy").value(privacyName(privacy)).end().end();
    return editPlaylist(playlistId, action.str(), accessToken, cancel);
}

core::Result<core::Unit> Client::removeFromPlaylist(const std::string& playlistId, const Video& video,
                                                    const std::string& accessToken,
                                                    const core::CancelToken& cancel) const {
    json::Writer action;
    action.array().object();
    if (!video.setVideoId.empty()) {
        action.key("action").value("ACTION_REMOVE_VIDEO").key("setVideoId").value(video.setVideoId);
    } else {
        action.key("action").value("ACTION_REMOVE_VIDEO_BY_VIDEO_ID").key("removedVideoId").value(video.id);
    }
    action.end().end();
    return editPlaylist(playlistId, action.str(), accessToken, cancel);
}

core::Result<core::Unit> Client::movePlaylistVideo(const std::string& playlistId, const std::string& setVideoId,
                                                   const std::string& neighbourSetVideoId, bool before,
                                                   const std::string& accessToken,
                                                   const core::CancelToken& cancel) const {
    if (setVideoId.empty() || neighbourSetVideoId.empty()) {
        return notOffered("playlist order");
    }
    json::Writer action;
    action.array().object().key("action").value(before ? "ACTION_MOVE_VIDEO_BEFORE" : "ACTION_MOVE_VIDEO_AFTER");
    action.key("setVideoId").value(setVideoId);
    action.key(before ? "movedSetVideoIdSuccessor" : "movedSetVideoIdPredecessor").value(neighbourSetVideoId);
    action.end().end();
    return editPlaylist(playlistId, action.str(), accessToken, cancel);
}

core::Result<core::Unit> Client::savePlaylist(const std::string& playlistId, bool saved,
                                              const std::string& accessToken, const core::CancelToken& cancel) const {
    json::Writer target;
    target.object().key("playlistId").value(playlistId).end();
    return done(saved ? "like/like" : "like/removelike", {}, accessToken, cancel, {{"target", target.str()}});
}

core::Result<VideoPage> Client::likedVideos(const std::string& accessToken, const core::CancelToken& cancel) const {
    return feed("VLLL", accessToken, cancel);
}

core::Result<core::Unit> Client::removeFromHistory(const Video& tile, const std::string& accessToken,
                                                   const core::CancelToken& cancel) const {
    std::string token = tile.feedbackRemove;
    if (token.empty()) {
        const auto menu = tileMenu(tile, accessToken, cancel);
        if (!menu.ok()) {
            return menu.error();
        }
        token = menu.value().remove;
    }
    if (token.empty()) {
        return notOffered("history removal");
    }
    const auto reply = sendFeedback(token, accessToken, cancel);
    if (!reply.ok()) {
        return reply.error();
    }
    if (!reply.value().processed) {
        return core::makeError(core::ErrorKind::BadResponse, "feedback: not processed");
    }
    return core::Unit{};
}

core::Result<core::Unit> Client::clearHistory(const std::string& accessToken, const core::CancelToken& cancel) const {
    return done("history/clear_watch_history", {}, accessToken, cancel);
}

core::Result<core::Unit> Client::clearSearchHistory(const std::string& accessToken,
                                                    const core::CancelToken& cancel) const {
    return done("history/clear_search_history", {}, accessToken, cancel);
}

core::Result<core::Unit> Client::setHistoryPaused(bool paused, const std::string& accessToken,
                                                  const core::CancelToken& cancel) const {
    return done(paused ? "history/pause_watch_history" : "history/resume_watch_history", {}, accessToken, cancel);
}

core::Result<bool> Client::historyPaused(const std::string& accessToken, const core::CancelToken& cancel) const {
    return parsed<bool>(act("browse", {{"browseId", "FEhistory"}}, accessToken, cancel), parseHistoryPaused);
}

core::Result<NotificationPage> Client::notifications(const std::string& accessToken,
                                                     const core::CancelToken& cancel) const {
    return parsed<NotificationPage>(
        act("notification/get_notification_menu",
            {{"notificationsMenuRequestType", "NOTIFICATIONS_MENU_REQUEST_TYPE_INBOX"}}, accessToken, cancel),
        parseNotifications);
}

core::Result<NotificationPage> Client::notificationsMore(const std::string& continuation,
                                                         const std::string& accessToken,
                                                         const core::CancelToken& cancel) const {
    return parsed<NotificationPage>(
        act("notification/get_notification_menu", {{"ctoken", continuation}}, accessToken, cancel),
        parseNotifications);
}

core::Result<int> Client::unseenNotifications(const std::string& accessToken, const core::CancelToken& cancel) const {
    return parsed<int>(act("notification/get_unseen_count", {}, accessToken, cancel), parseUnseenCount);
}

core::Result<core::Unit> Client::hideNotification(const Notification& notification, const std::string& accessToken,
                                                  const core::CancelToken& cancel) const {
    if (notification.hideToken.empty()) {
        return notOffered("hiding a notification");
    }
    return done("notification/record_interactions",
                {{"serializedRecordNotificationInteractionsRequest", notification.hideToken}}, accessToken, cancel);
}

core::Result<core::Unit> Client::setBell(const std::string& channelId, BellLevel level,
                                         const std::string& accessToken, const core::CancelToken& cancel) const {
    if (level == BellLevel::Unknown) {
        return notOffered("notification level");
    }
    const std::uint64_t index = level == BellLevel::Personalized ? 1 : level == BellLevel::All ? 2 : 3;
    const std::string params = proto::params(
        proto::Message().text(1, channelId).message(2, proto::Message().number(1, index)).number(3, 0).number(4, 4));
    return done("notification/modify_channel_preference", {{"params", params}}, accessToken, cancel);
}

core::Result<FeedbackReply> Client::sendFeedback(const std::string& feedbackToken, const std::string& accessToken,
                                                 const core::CancelToken& cancel) const {
    if (feedbackToken.empty()) {
        return notOffered("feedback");
    }
    return parsed<FeedbackReply>(
        act("feedback", {}, accessToken, cancel, {{"feedbackTokens", list(feedbackToken)}}), parseFeedback);
}

core::Result<ChatPage> Client::liveChatSignedIn(const std::string& continuation, const std::string& accessToken,
                                                const core::CancelToken& cancel) const {
    return parsed<ChatPage>(
        act("live_chat/get_live_chat", {{"continuation", continuation}}, accessToken, cancel), parseLiveChat);
}

core::Result<core::Unit> Client::sendChatMessage(const std::string& videoId, const std::string& channelId,
                                                 const std::string& text, const std::string& accessToken,
                                                 const std::string& sendParams, const core::CancelToken& cancel) const {
    std::string params = sendParams;
    if (params.empty()) {
        const proto::Message ids = proto::Message().text(1, channelId).text(2, videoId);
        params = proto::base64(
            proto::params(proto::Message().message(1, proto::Message().message(5, ids)).number(2, 1).number(3, 4)));
    }
    json::Writer message;
    message.object().key("textSegments").array().object().key("text").value(text).end().end().end();
    const auto body = act("live_chat/send_message", {{"params", params}, {"clientMessageId", randomUuid()}},
                          accessToken, cancel, {{"richMessage", message.str()}});
    if (!body.ok()) {
        return body.error();
    }
    const auto doc = json::Document::parse(body.value());
    bool added = false;
    yyjson_val* actions = doc ? json::array(doc->root(), "actions") : nullptr;
    for (std::size_t i = 0; actions != nullptr && i < yyjson_arr_size(actions); ++i) {
        added = added || json::field(yyjson_arr_get(actions, i), "addChatItemAction") != nullptr;
    }
    if (!added) {
        return core::makeError(core::ErrorKind::BadResponse, "live chat: message not shown");
    }
    return core::Unit{};
}

}  // namespace playtube::youtube
