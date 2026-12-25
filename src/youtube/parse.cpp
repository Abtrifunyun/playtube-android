#include "youtube/parse.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <iterator>
#include <map>
#include <set>

#include "core/json.hpp"
#include "core/utf.hpp"

namespace playtube::youtube {

namespace {

constexpr std::size_t kMaxDescription = 16 * 1024;  // bytes of a video's description kept

namespace json = core::json;
using V = yyjson_val*;

core::Error badReply(const char* what) { return core::makeError(core::ErrorKind::BadResponse, what); }

V at(V object, const char* key) { return json::field(object, key); }

V item(V array, std::size_t index) {
    return yyjson_is_arr(array) && index < yyjson_arr_size(array) ? yyjson_arr_get(array, index) : nullptr;
}

std::size_t count(V array) { return yyjson_is_arr(array) ? yyjson_arr_size(array) : 0; }

// A text of any of YouTube's shapes: a plain string, {"simpleText"}, {"runs":[{"text"}]} or {"content"}.
std::string readText(V value) {
    if (value == nullptr) {
        return {};
    }
    if (yyjson_is_str(value)) {
        return json::textOf(value);
    }
    if (V simple = at(value, "simpleText")) {
        return json::textOf(simple);
    }
    if (V runs = at(value, "runs")) {
        std::string out;
        for (std::size_t i = 0; i < count(runs) && out.size() < json::kMaxString; ++i) {
            out += json::string(item(runs, i), "text");
        }
        return out;
    }
    return json::string(value, "content");
}

std::string https(std::string url) {
    if (url.rfind("//", 0) == 0) {
        return "https:" + url;
    }
    return url.rfind("https://", 0) == 0 ? url : std::string();
}

// The largest picture at most `maxWidth` wide (else the smallest), from [{url, width}].
std::string bestImage(V list, int maxWidth = 720) {
    std::string best;
    std::int64_t bestWidth = -1;
    std::string smallest;
    std::int64_t smallestWidth = -1;
    for (std::size_t i = 0; i < count(list); ++i) {
        V image = item(list, i);
        const std::string url = https(json::string(image, "url"));
        const std::int64_t width = json::integer(image, "width", 0);
        if (url.empty()) {
            continue;
        }
        if (width <= maxWidth && width > bestWidth) {
            best = url;
            bestWidth = width;
        }
        if (smallestWidth < 0 || width < smallestWidth) {
            smallest = url;
            smallestWidth = width;
        }
    }
    return !best.empty() ? best : smallest;
}

// Calls `visit` with the value of every field named `key`, anywhere below `node` (fields named in `skip` are not
// entered). Depth-bounded.
template <typename F>
void forEach(V node, const char* key, F&& visit, const std::set<std::string>& skip = {}, int depth = 0) {
    if (node == nullptr || depth > kMaxDepth) {
        return;
    }
    if (yyjson_is_obj(node)) {
        yyjson_obj_iter iter;
        yyjson_obj_iter_init(node, &iter);
        while (V k = yyjson_obj_iter_next(&iter)) {
            V value = yyjson_obj_iter_get_val(k);
            const char* name = yyjson_get_str(k);
            if (name != nullptr && std::strcmp(name, key) == 0) {
                visit(value);
            }
            if (name == nullptr || skip.count(name) == 0) {
                forEach(value, key, visit, skip, depth + 1);
            }
        }
    } else if (yyjson_is_arr(node)) {
        yyjson_arr_iter iter;
        yyjson_arr_iter_init(node, &iter);
        while (V value = yyjson_arr_iter_next(&iter)) {
            forEach(value, key, visit, skip, depth + 1);
        }
    }
}

// forEach for several keys at once, in the reply's order: `visit(key, value)`.
template <typename F>
void forEachOf(V node, const std::set<std::string>& keys, F&& visit, int depth = 0) {
    if (node == nullptr || depth > kMaxDepth) {
        return;
    }
    if (yyjson_is_obj(node)) {
        yyjson_obj_iter iter;
        yyjson_obj_iter_init(node, &iter);
        while (V k = yyjson_obj_iter_next(&iter)) {
            V value = yyjson_obj_iter_get_val(k);
            const char* name = yyjson_get_str(k);
            if (name != nullptr && keys.count(name) != 0) {
                visit(std::string(name), value);
            }
            forEachOf(value, keys, visit, depth + 1);
        }
    } else if (yyjson_is_arr(node)) {
        yyjson_arr_iter iter;
        yyjson_arr_iter_init(node, &iter);
        while (V value = yyjson_arr_iter_next(&iter)) {
            forEachOf(value, keys, visit, depth + 1);
        }
    }
}

V first(V node, const char* key) {
    V found = nullptr;
    forEach(node, key, [&](V value) {
        if (found == nullptr) {
            found = value;
        }
    });
    return found;
}

void add(VideoPage& page, Video video) {
    if (video.id.empty() || page.items.size() >= kMaxItems) {
        return;
    }
    for (const Video& existing : page.items) {
        if (existing.id == video.id) {
            return;
        }
    }
    page.items.push_back(std::move(video));
}

// The token of the last "load more" item (headers, chips and side panels have their own, not wanted here).
std::string continuationOf(V root) {
    std::string token;
    forEach(
        root, "continuationItemRenderer",
        [&](V renderer) {
            const std::string found =
                json::string(at(at(renderer, "continuationEndpoint"), "continuationCommand"), "token");
            if (!found.empty()) {
                token = found;
            }
        },
        {"header", "engagementPanels", "chipBar", "engagementPanel"});
    return token;
}

std::string channelBrowseId(V endpoint) {
    const std::string id = json::string(at(endpoint, "browseEndpoint"), "browseId");
    return id.rfind("UC", 0) == 0 ? id : std::string();
}

std::string firstChannelId(V node) {
    std::string id;
    forEach(node, "browseEndpoint", [&](V browse) {
        const std::string found = json::string(browse, "browseId");
        if (id.empty() && found.rfind("UC", 0) == 0) {
            id = found;
        }
    });
    return id;
}

bool verifiedBadge(V badges) {
    bool verified = false;
    forEach(badges, "metadataBadgeRenderer", [&](V badge) {
        const std::string style = json::string(badge, "style");
        verified = verified || style == "BADGE_STYLE_TYPE_VERIFIED" || style == "BADGE_STYLE_TYPE_VERIFIED_ARTIST";
    });
    return verified;
}

std::string avatarOf(V decorated) {
    return bestImage(at(at(at(at(at(decorated, "decoratedAvatarViewModel"), "avatar"), "avatarViewModel"), "image"),
                        "sources"),
                     176);
}

std::string anyToken(V node) {
    std::string token;
    for (const char* key : {"continuationCommand", "reloadContinuationData", "nextContinuationData"}) {
        if (V data = first(node, key)) {
            token = json::string(data, "token");
            if (token.empty()) {
                token = json::string(data, "continuation");
            }
            if (!token.empty()) {
                break;
            }
        }
    }
    return token;
}

void readFeedback(V command, const std::string& icon, TileMenu& menu) {
    V feedback = at(command, "feedbackEndpoint");
    if (feedback == nullptr) {
        V list = at(at(command, "commandExecutorCommand"), "commands");
        for (std::size_t i = 0; i < count(list) && feedback == nullptr; ++i) {
            feedback = at(item(list, i), "feedbackEndpoint");
        }
    }
    if (feedback != nullptr) {
        const std::string token = json::string(feedback, "feedbackToken");
        bool dismissal = icon == "NOT_INTERESTED";
        V actions = at(feedback, "actions");
        for (std::size_t i = 0; i < count(actions); ++i) {
            dismissal = dismissal || json::string(at(item(actions, i), "openClientOverlayAction"), "type") ==
                                         "CLIENT_OVERLAY_TYPE_DISMISSAL_FOLLOW_UP";
        }
        std::string& slot = dismissal ? menu.notInterested : icon == "REMOVE" ? menu.dontRecommend : menu.remove;
        if (slot.empty()) {
            slot = token;
        }
        return;
    }
    if (V popup = at(command, "openPopupAction")) {
        if (V nested = first(popup, "feedbackEndpoint"); nested != nullptr && menu.dontRecommend.empty()) {
            menu.dontRecommend = json::string(nested, "feedbackToken");
        }
    }
}

void readMenuCommand(V command, const std::string& icon, TileMenu& menu) {
    if (command == nullptr) {
        return;
    }
    readFeedback(command, icon, menu);
    if (menu.channelId.empty()) {
        menu.channelId = channelBrowseId(command);
        V list = at(at(command, "commandExecutorCommand"), "commands");
        for (std::size_t i = 0; i < count(list) && menu.channelId.empty(); ++i) {
            menu.channelId = channelBrowseId(item(list, i));
        }
    }
    if (menu.setVideoId.empty()) {
        forEach(command, "playlistEditEndpoint", [&](V edit) {
            V actions = at(edit, "actions");
            for (std::size_t i = 0; i < count(actions) && menu.setVideoId.empty(); ++i) {
                menu.setVideoId = json::string(item(actions, i), "setVideoId");
            }
        });
    }
}

TileMenu readMenu(V node) {
    TileMenu menu;
    V items = at(at(node, "menuRenderer"), "items");
    for (std::size_t i = 0; i < count(items) && i < 40; ++i) {
        for (const char* kind : {"menuServiceItemRenderer", "menuNavigationItemRenderer"}) {
            V entry = at(item(items, i), kind);
            const std::string icon = json::string(at(entry, "icon"), "iconType");
            for (const char* command : {"serviceEndpoint", "command", "navigationEndpoint"}) {
                readMenuCommand(at(entry, command), icon, menu);
            }
        }
    }
    V list = at(first(node, "listViewModel"), "listItems");
    for (std::size_t i = 0; i < count(list) && i < 40; ++i) {
        V entry = at(item(list, i), "listItemViewModel");
        const std::string icon = json::string(item(at(at(entry, "leadingImage"), "sources"), 0), "imageName");
        readMenuCommand(at(at(at(at(entry, "rendererContext"), "commandContext"), "onTap"), "innertubeCommand"), icon,
                        menu);
    }
    return menu;
}

void readTileMenu(V tile, Video& video) {
    V press = at(tile, "onLongPressCommand");
    V menu = at(at(press, "showMenuCommand"), "menu");
    if (menu == nullptr) {
        menu = at(tile, "menu");
    }
    V panel = at(press, "showEngagementPanelEndpoint");
    if (menu == nullptr && panel != nullptr) {
        menu = at(panel, "engagementPanel");
        if (menu == nullptr) {
            video.menuPanelId = json::string(at(panel, "identifier"), "tag");
            video.menuPanelParams = json::string(at(panel, "globalConfiguration"), "params");
        }
    }
    TileMenu found = readMenu(menu);
    video.feedbackNotInterested = std::move(found.notInterested);
    video.feedbackDontRecommend = std::move(found.dontRecommend);
    video.feedbackRemove = std::move(found.remove);
    video.setVideoId = std::move(found.setVideoId);
    if (video.channelId.empty()) {
        video.channelId = std::move(found.channelId);
    }
}

std::optional<Video> fromVideoRenderer(V renderer) {
    Video video;
    video.id = json::string(renderer, "videoId");
    if (video.id.empty()) {
        return std::nullopt;
    }
    video.title = readText(at(renderer, "title"));
    V owner = at(renderer, "ownerText") != nullptr ? at(renderer, "ownerText") : at(renderer, "longBylineText");
    video.channelName = readText(owner);
    video.channelId = json::string(at(at(item(at(owner, "runs"), 0), "navigationEndpoint"), "browseEndpoint"),
                                   "browseId");
    video.durationText = readText(at(renderer, "lengthText"));
    video.durationSeconds = parseDuration(video.durationText);
    video.viewsText = readText(at(renderer, "viewCountText"));
    video.publishedText = readText(at(renderer, "publishedTimeText"));
    video.thumbnail = jpegThumbnail(bestImage(at(at(renderer, "thumbnail"), "thumbnails")));
    // a live stream has no length (and a scheduled one has its event data)
    video.live = video.durationText.empty() && at(renderer, "upcomingEventData") == nullptr;
    forEach(at(renderer, "badges"), "metadataBadgeRenderer", [&](V badge) {
        video.live = video.live || json::string(badge, "style") == "BADGE_STYLE_TYPE_LIVE_NOW";
    });
    forEach(at(renderer, "thumbnailOverlays"), "thumbnailOverlayTimeStatusRenderer", [&](V overlay) {
        video.live = video.live || json::string(overlay, "style") == "LIVE";
    });
    forEach(at(renderer, "thumbnailOverlays"), "thumbnailOverlayResumePlaybackRenderer", [&](V overlay) {
        const std::int64_t percent = json::integer(overlay, "percentDurationWatched", -1);
        video.percentWatched = percent >= 0 && percent <= 100 ? static_cast<int>(percent) : -1;
    });
    V avatar = at(at(at(renderer, "channelThumbnailSupportedRenderers"), "channelThumbnailWithLinkRenderer"),
                  "thumbnail");
    if (avatar == nullptr) {
        avatar = at(renderer, "channelThumbnail");
    }
    video.channelAvatar = bestImage(at(avatar, "thumbnails"), 176);
    video.channelVerified = verifiedBadge(at(renderer, "ownerBadges"));
    return video;
}

std::vector<std::vector<std::string>> metadataRows(V contentMetadata) {
    std::vector<std::vector<std::string>> rows;
    V list = at(contentMetadata, "metadataRows");
    for (std::size_t r = 0; r < count(list) && r < 8; ++r) {
        std::vector<std::string> parts;
        V partList = at(item(list, r), "metadataParts");
        for (std::size_t p = 0; p < count(partList) && p < 8; ++p) {
            const std::string part = readText(at(item(partList, p), "text"));
            if (!part.empty()) {
                parts.push_back(part);
            }
        }
        if (!parts.empty()) {
            rows.push_back(std::move(parts));
        }
    }
    return rows;
}

std::optional<Video> fromLockup(V lockup) {
    if (json::string(lockup, "contentType") != "LOCKUP_CONTENT_TYPE_VIDEO") {
        return std::nullopt;
    }
    Video video;
    video.id = json::string(lockup, "contentId");
    V meta = at(at(lockup, "metadata"), "lockupMetadataViewModel");
    video.title = readText(at(meta, "title"));
    const auto rows = metadataRows(at(at(meta, "metadata"), "contentMetadataViewModel"));
    std::vector<std::string> stats;
    if (rows.size() >= 2) {  // channel, then views · date (related videos)
        video.channelName = rows[0][0];
        stats = rows[1];
    } else if (!rows.empty() && rows[0].size() >= 3) {
        video.channelName = rows[0][0];
        stats.assign(rows[0].begin() + 1, rows[0].end());
    } else if (!rows.empty()) {  // views · date (a channel's own videos)
        stats = rows[0];
    }
    video.channelAvatar = avatarOf(at(meta, "image"));
    video.channelId = firstChannelId(at(meta, "image"));
    if (video.channelId.empty()) {
        video.channelId = firstChannelId(at(meta, "metadata"));
    }
    if (!stats.empty()) {
        video.viewsText = stats[0];
    }
    if (stats.size() > 1) {
        video.publishedText = stats[1];
    }
    V image = at(at(lockup, "contentImage"), "thumbnailViewModel");
    video.thumbnail = jpegThumbnail(bestImage(at(at(image, "image"), "sources")));
    forEach(at(lockup, "contentImage"), "thumbnailBadgeViewModel", [&](V badge) {
        const std::string label = json::string(badge, "text");
        if (json::string(badge, "badgeStyle") == "THUMBNAIL_OVERLAY_BADGE_STYLE_LIVE") {
            video.live = true;
        } else if (video.durationText.empty() && parseDuration(label) > 0) {
            video.durationText = label;
            video.durationSeconds = parseDuration(label);
        }
    });
    return video;
}

// Mixes ("RD…") are endless radio lists that cannot be browsed as a playlist.
bool browsablePlaylist(const std::string& id) { return !id.empty() && id.rfind("RD", 0) != 0; }

std::optional<Video> fromPlaylistLockup(V lockup) {
    const std::string type = json::string(lockup, "contentType");
    if (type != "LOCKUP_CONTENT_TYPE_PLAYLIST" && type != "LOCKUP_CONTENT_TYPE_PODCAST") {
        return std::nullopt;
    }
    Video playlist;
    playlist.playlist = true;
    playlist.id = json::string(lockup, "contentId");
    if (!browsablePlaylist(playlist.id)) {
        return std::nullopt;
    }
    V meta = at(at(lockup, "metadata"), "lockupMetadataViewModel");
    playlist.title = readText(at(meta, "title"));
    const auto rows = metadataRows(at(at(meta, "metadata"), "contentMetadataViewModel"));
    if (!rows.empty() && rows[0].size() >= 2) {  // owner · "Playlist" (search); a channel's own: "Playlist" only
        playlist.channelName = rows[0][0];
    }
    V image = at(at(at(lockup, "contentImage"), "collectionThumbnailViewModel"), "primaryThumbnail");
    playlist.thumbnail = jpegThumbnail(bestImage(at(at(at(image, "thumbnailViewModel"), "image"), "sources")));
    forEach(image, "thumbnailBadgeViewModel", [&](V badge) {
        if (playlist.videoCountText.empty()) {
            playlist.videoCountText = json::string(badge, "text");
        }
    });
    return playlist;
}

// The token of a continuation item: a "load more" endpoint, or a "show more replies" button.
std::string continuationToken(V renderer) {
    std::string token = json::string(at(at(renderer, "continuationEndpoint"), "continuationCommand"), "token");
    if (token.empty()) {
        token = json::string(at(at(at(at(renderer, "button"), "buttonRenderer"), "command"), "continuationCommand"),
                             "token");
    }
    return token;
}

std::optional<json::Document> parseJson(std::string_view text) { return json::Document::parse(text); }

// A count written as a string ("213", "77000000"): 0 when not a number, capped at `max`.
long long boundedNumber(const std::string& text, long long max) {
    long long value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') {
            return 0;
        }
        value = value * 10 + (c - '0');
        if (value > max) {
            return max;
        }
    }
    return value;
}

int boundedInt(std::int64_t value, std::int64_t low, std::int64_t high, int fallback) {
    return value < low || value > high ? fallback : static_cast<int>(value);
}

// "1080p" -> 1080
int leadingNumber(const std::string& text, int max) {
    const std::size_t end = text.find_first_not_of("0123456789");
    return static_cast<int>(boundedNumber(text.substr(0, end), max));
}

constexpr long long kMaxSeconds = 1000000000;  // about 31 years
constexpr long long kMaxBytes = 1LL << 50;

std::string redirectTarget(const std::string& url);

}  // namespace

std::string jpegThumbnail(const std::string& url) {
    // /vi/<id>/, /vi_webp/<id>/ or /vi_lc/<id>/ (localised for the reply's language, signed only)
    std::size_t vi = std::string::npos;
    std::size_t prefix = 0;
    for (const char* folder : {"/vi/", "/vi_webp/", "/vi_lc/"}) {
        vi = url.find(folder);
        if (vi != std::string::npos) {
            prefix = std::strlen(folder);
            break;
        }
    }
    if (vi == std::string::npos) {
        return url;
    }
    const std::size_t idEnd = url.find('/', vi + prefix);
    if (idEnd == std::string::npos) {
        return url;
    }
    const std::string name = url.substr(idEnd + 1, url.find('?', idEnd) - idEnd - 1);
    // hq720.jpg exists when the reply named it, localised (hq720_fr.jpg) or not; every video has hqdefault.jpg
    const bool wide = name == "hq720.jpg" || (name.rfind("hq720_", 0) == 0 && url.find("/vi_lc/") == vi);
    return url.substr(0, vi) + "/vi/" + url.substr(vi + prefix, idEnd - vi - prefix) + "/" +
           (wide ? "hq720.jpg" : "hqdefault.jpg");
}

int parseDuration(std::string_view text) {
    int total = 0;
    int field = 0;
    int fields = 0;
    bool digit = false;
    for (char c : text) {
        if (c >= '0' && c <= '9') {
            field = field * 10 + (c - '0');
            digit = true;
            if (field > 100000) {
                return 0;
            }
        } else if (c == ':' && digit) {
            if (fields == 2) {
                return 0;
            }
            total = total * 60 + field;
            field = 0;
            digit = false;
            ++fields;
        } else {
            return 0;
        }
    }
    if (!digit || fields == 0 || fields > 2) {
        return 0;
    }
    return total * 60 + field;
}

// 11 characters of A-Z a-z 0-9 - _ (it goes into a picture's address)
bool validVideoId(const std::string& id) {
    if (id.size() != 11) {
        return false;
    }
    for (char c : id) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) {
            return false;
        }
    }
    return true;
}

// A Short in search results or a channel's Shorts tab (shortsLockupViewModel): its id, title, views and its upright
// first frame (frame0.jpg answers without a signature, unlike the reply's own picture)
std::optional<Video> fromShortsLockup(V lockup) {
    Video video;
    video.id = json::string(at(at(at(lockup, "onTap"), "innertubeCommand"), "reelWatchEndpoint"), "videoId");
    if (!validVideoId(video.id)) {
        return std::nullopt;
    }
    V overlay = at(lockup, "overlayMetadata");
    video.title = readText(at(overlay, "primaryText"));
    video.viewsText = readText(at(overlay, "secondaryText"));
    // the reply's picture is signed (it may answer WebP): its folder's frame0.jpg instead, upright and unsigned
    const std::string picture =
        bestImage(at(at(at(at(lockup, "thumbnailViewModel"), "thumbnailViewModel"), "image"), "sources"));
    const std::string folder = "/vi/" + video.id + "/";
    const std::size_t found = picture.find(folder);
    video.thumbnail = found != std::string::npos && picture.rfind("https://", 0) == 0
                          ? picture.substr(0, found + folder.size()) + "frame0.jpg"
                          : "https://i.ytimg.com/vi/" + video.id + "/frame0.jpg";
    video.isShort = true;
    return video;
}

// A channel in search results (channelRenderer): its id, name, handle, subscribers and avatar
std::optional<Video> fromChannelRenderer(V renderer) {
    Video video;
    video.id = json::string(renderer, "channelId");
    if (video.id.rfind("UC", 0) != 0 || video.id.size() > 64) {
        return std::nullopt;
    }
    video.title = readText(at(renderer, "title"));
    video.channelName = readText(at(renderer, "subscriberCountText"));  // the handle, in this renderer
    video.viewsText = readText(at(renderer, "videoCountText"));        // the subscribers, in this one
    video.thumbnail = bestImage(at(at(renderer, "thumbnail"), "thumbnails"), 176);
    video.isChannel = true;
    video.channelAvatar = video.thumbnail;
    video.channelVerified = verifiedBadge(at(renderer, "ownerBadges"));
    return video;
}

namespace {

void readTabs(V root, std::vector<PageTab>& tabs) {
    forEach(root, "tabRenderer", [&](V entry) {
        V browse = at(at(entry, "endpoint"), "browseEndpoint");
        PageTab tab{readText(at(entry, "title")), json::string(browse, "browseId"), json::string(browse, "params"),
                    json::boolean(entry, "selected", false)};
        if (!tab.title.empty() && !tab.browseId.empty() && tabs.size() < 40) {
            tabs.push_back(std::move(tab));
        }
    }, {"content"});
}

std::optional<Video> fromPlaylistOrMix(V lockup) {
    const std::string type = json::string(lockup, "contentType");
    if (type != "LOCKUP_CONTENT_TYPE_COURSE" && type != "LOCKUP_CONTENT_TYPE_STATION" &&
        type != "LOCKUP_CONTENT_TYPE_ALBUM") {
        if (auto playlist = fromPlaylistLockup(lockup)) {
            return playlist;
        }
        if (type != "LOCKUP_CONTENT_TYPE_PLAYLIST") {
            return std::nullopt;
        }
    }
    Video list;
    list.playlist = true;
    list.id = json::string(lockup, "contentId");
    if (list.id.empty()) {
        return std::nullopt;
    }
    list.mix = !browsablePlaylist(list.id) && list.id.rfind("RDCLAK", 0) != 0;
    V meta = at(at(lockup, "metadata"), "lockupMetadataViewModel");
    list.title = readText(at(meta, "title"));
    const auto rows = metadataRows(at(at(meta, "metadata"), "contentMetadataViewModel"));
    if (!rows.empty()) {
        list.channelName = rows[0][0];
    }
    V image = first(at(lockup, "contentImage"), "thumbnailViewModel");
    list.thumbnail = jpegThumbnail(bestImage(at(at(image, "image"), "sources")));
    forEach(image, "thumbnailBadgeViewModel", [&](V badge) {
        if (list.videoCountText.empty()) {
            list.videoCountText = json::string(badge, "text");
        }
    });
    list.firstVideoId = json::string(first(at(lockup, "rendererContext"), "watchEndpoint"), "videoId");
    return list;
}

void readSearchNotes(V root, VideoPage& page) {
    if (V showing = first(root, "showingResultsForRenderer")) {
        page.correctedQuery = readText(at(showing, "correctedQuery"));
        page.originalQuery = readText(at(showing, "originalQuery"));
        page.originalParams =
            json::string(at(at(showing, "originalQueryEndpoint"), "searchEndpoint"), "params");
    }
    if (V mean = first(root, "didYouMeanRenderer")) {
        page.didYouMean = readText(at(mean, "correctedQuery"));
    }
    forEach(root, "lockupViewModel", [&](V lockup) {
        if (auto list = fromPlaylistOrMix(lockup); list && list->mix && page.mixes.size() < 20) {
            page.mixes.push_back(std::move(*list));
        }
    });
}

std::string aboutToken(V root) {
    V header = first(root, "pageHeaderViewModel");
    std::string token = anyToken(at(header, "description"));
    if (token.empty()) {
        token = anyToken(at(header, "attribution"));
    }
    return token;
}

}  // namespace

core::Result<VideoPage> parseSearch(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("search: not JSON");
    }
    VideoPage page;
    VideoPage shorts;  // a plain search's Shorts shelf is left out; a search for Shorts gives only them
    forEachOf(doc->root(), {"videoRenderer", "lockupViewModel", "shortsLockupViewModel", "channelRenderer"},
              [&](const std::string& key, V value) {
        if (key == "channelRenderer") {
            if (auto found = fromChannelRenderer(value)) {
                add(page, std::move(*found));
            }
            return;
        }
        if (key == "shortsLockupViewModel") {
            if (auto found = fromShortsLockup(value)) {
                add(shorts, std::move(*found));
            }
            return;
        }
        auto found = key == "videoRenderer" ? fromVideoRenderer(value) : fromPlaylistLockup(value);
        if (found) {
            add(page, std::move(*found));
        }
    });
    if (page.items.empty()) {
        page.items = std::move(shorts.items);
    }
    page.continuation = continuationOf(doc->root());
    readSearchNotes(doc->root(), page);
    return page;
}

core::Result<ChannelPage> parseChannel(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("channel: not JSON");
    }
    ChannelPage page;
    readTabs(doc->root(), page.tabs);
    page.aboutContinuation = aboutToken(doc->root());
    if (V header = first(doc->root(), "pageHeaderViewModel")) {
        Channel& channel = page.channel;
        channel.name = readText(at(at(header, "title"), "dynamicTextViewModel") != nullptr
                                ? at(at(at(header, "title"), "dynamicTextViewModel"), "text")
                                : at(header, "title"));
        V avatar = at(at(at(at(header, "image"), "decoratedAvatarViewModel"), "avatar"), "avatarViewModel");
        channel.avatar = bestImage(at(at(avatar, "image"), "sources"), 176);
        const auto rows = metadataRows(at(at(header, "metadata"), "contentMetadataViewModel"));
        for (const auto& row : rows) {
            for (const std::string& part : row) {
                if (part.rfind("@", 0) == 0 && channel.handle.empty()) {
                    channel.handle = part;
                } else if (channel.subscribersText.empty() && !channel.handle.empty()) {
                    channel.subscribersText = part;
                }
            }
        }
        channel.description = readText(at(at(at(header, "description"), "descriptionPreviewViewModel"), "description"));
        V banner = at(at(at(header, "banner"), "imageBannerViewModel"), "image");
        channel.banner = bestImage(at(banner, "sources"), 2560);
        forEach(at(at(at(header, "title"), "dynamicTextViewModel"), "text"), "attachmentRuns", [&](V runs) {
            channel.verified = channel.verified || count(runs) > 0;
        });
    }
    V grid = first(doc->root(), "richGridRenderer");
    forEachOf(grid != nullptr ? grid : doc->root(), {"lockupViewModel", "shortsLockupViewModel"},
              [&](const std::string& key, V lockup) {
        if (auto video = key == "lockupViewModel" ? fromLockup(lockup) : fromShortsLockup(lockup)) {
            if (video->channelAvatar.empty()) {
                video->channelAvatar = page.channel.avatar;
            }
            add(page.videos, std::move(*video));
        }
    });
    page.videos.continuation = continuationOf(grid != nullptr ? grid : doc->root());
    V chips = at(at(at(grid, "header"), "chipBarViewModel"), "chips");
    for (std::size_t i = 0; i < count(chips) && i < 20; ++i) {
        V chip = at(item(chips, i), "chipViewModel");
        SortChoice sort{json::string(chip, "text"), anyToken(at(chip, "tapCommand")),
                        json::boolean(chip, "selected", false)};
        if (!sort.label.empty() && !sort.token.empty()) {
            page.sorts.push_back(std::move(sort));
        }
    }
    return page;
}

core::Result<VideoPage> parseChannelMore(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("channel: not JSON");
    }
    VideoPage page;
    forEachOf(doc->root(), {"lockupViewModel", "shortsLockupViewModel"}, [&](const std::string& key, V lockup) {
        if (auto video = key == "lockupViewModel" ? fromLockup(lockup) : fromShortsLockup(lockup)) {
            add(page, std::move(*video));
        }
    });
    page.continuation = continuationOf(doc->root());
    return page;
}

namespace {

long long milliseconds(V object, const char* key) {
    V value = at(object, key);
    return yyjson_is_str(value) ? boundedNumber(json::textOf(value), kMaxSeconds * 1000)
                                : static_cast<long long>(json::integer(object, key, 0));
}

void readNextExtras(V root, NextReply& reply) {
    forEach(at(root, "frameworkUpdates"), "markersList", [&](V list) {
        if (json::string(list, "markerType") != "MARKER_TYPE_HEATMAP" || !reply.heatmap.empty()) {
            return;
        }
        V markers = at(list, "markers");
        for (std::size_t i = 0; i < count(markers) && reply.heatmap.size() < 1000; ++i) {
            V marker = item(markers, i);
            HeatPoint point;
            point.start = static_cast<double>(milliseconds(marker, "startMillis")) / 1000.0;
            point.duration = static_cast<double>(milliseconds(marker, "durationMillis")) / 1000.0;
            point.intensity = std::min(1.0, std::max(0.0, json::number(marker, "intensityScoreNormalized", 0)));
            reply.heatmap.push_back(point);
        }
        V decoration = item(at(at(list, "markersDecoration"), "timedMarkerDecorations"), 0);
        if (decoration != nullptr) {
            reply.mostReplayedAt = static_cast<double>(milliseconds(decoration, "decorationTimeMillis")) / 1000.0;
        }
    });
    V overlay = at(at(root, "playerOverlays"), "playerOverlayRenderer");
    VideoPage page;
    forEachOf(at(overlay, "endScreen"), {"endScreenVideoRenderer", "lockupViewModel"},
              [&](const std::string& key, V value) {
        auto video = key == "lockupViewModel" ? fromLockup(value) : fromVideoRenderer(value);
        if (!video) {
            return;
        }
        if (video->channelName.empty()) {
            video->channelName = readText(at(value, "shortBylineText"));
            video->channelId = firstChannelId(at(value, "shortBylineText"));
        }
        if (video->viewsText.empty()) {
            video->viewsText = readText(at(value, "shortViewCountText"));
        }
        add(page, std::move(*video));
    });
    reply.endScreen = std::move(page.items);
    if (V autoplay = at(at(overlay, "autoplay"), "playerOverlayAutoplayRenderer")) {
        Video video;
        video.id = json::string(autoplay, "videoId");
        video.title = readText(at(autoplay, "videoTitle"));
        video.channelName = readText(at(autoplay, "byline"));
        video.channelId = firstChannelId(at(autoplay, "byline"));
        video.viewsText = readText(at(autoplay, "shortViewCountText"));
        video.publishedText = readText(at(autoplay, "publishedTimeText"));
        video.thumbnail = jpegThumbnail(bestImage(at(at(autoplay, "background"), "thumbnails")));
        forEach(at(autoplay, "thumbnailOverlays"), "thumbnailOverlayTimeStatusRenderer", [&](V status) {
            video.durationText = readText(at(status, "text"));
            video.durationSeconds = parseDuration(video.durationText);
        });
        if (!video.id.empty()) {
            reply.upNext.push_back(std::move(video));
        }
    }
    forEach(at(root, "engagementPanels"), "compactInfocardRenderer", [&](V node) {
        V lockup = at(at(node, "content"), "mediaLockupRenderer");
        V endpoint = at(lockup, "endpoint");
        InfoCard card;
        card.title = readText(at(lockup, "title"));
        card.subtitle = readText(at(lockup, "subtitle"));
        card.thumbnail = bestImage(at(first(at(lockup, "thumbnailDetails"), "thumbnail"), "thumbnails"));
        if (card.thumbnail.empty()) {
            card.thumbnail = bestImage(first(at(lockup, "thumbnailDetails"), "thumbnails"));
        }
        card.videoId = json::string(at(endpoint, "watchEndpoint"), "videoId");
        card.playlistId = json::string(at(endpoint, "watchEndpoint"), "playlistId");
        card.channelId = channelBrowseId(endpoint);
        const std::string browse = json::string(at(endpoint, "browseEndpoint"), "browseId");
        if (card.playlistId.empty() && browse.rfind("VL", 0) == 0) {
            card.playlistId = browse.substr(2);
        }
        card.url = redirectTarget(json::string(at(endpoint, "urlEndpoint"), "url"));
        if (!card.title.empty() && reply.cards.size() < 20) {
            reply.cards.push_back(std::move(card));
        }
    });
}

}  // namespace

core::Result<NextReply> parseNext(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("next: not JSON");
    }
    NextReply reply;
    V secondary = first(doc->root(), "secondaryResults");
    VideoPage related;
    forEach(secondary != nullptr ? secondary : doc->root(), "lockupViewModel", [&](V lockup) {
        if (auto video = fromLockup(lockup)) {
            add(related, std::move(*video));
        }
    });
    forEach(secondary != nullptr ? secondary : doc->root(), "compactVideoRenderer", [&](V renderer) {
        if (auto video = fromVideoRenderer(renderer)) {
            add(related, std::move(*video));
        }
    });
    reply.related = std::move(related.items);
    reply.relatedContinuation = secondary != nullptr ? continuationOf(secondary) : std::string();
    forEach(doc->root(), "itemSectionRenderer", [&](V section) {
        if (reply.commentsContinuation.empty() &&
            json::string(section, "sectionIdentifier") == "comment-item-section") {
            if (V more = first(section, "continuationItemRenderer")) {
                reply.commentsContinuation = continuationToken(more);
            }
        }
    });
    // how many watched it and when it came out: the web page's header, or the TV page's
    V about = first(doc->root(), "videoPrimaryInfoRenderer");
    if (about == nullptr) {
        about = first(doc->root(), "videoMetadataRenderer");
    }
    reply.viewsText = readText(at(at(at(about, "viewCount"), "videoViewCountRenderer"), "viewCount"));
    reply.dateText = readText(at(about, "dateText"));
    if (V owner = first(doc->root(), "videoOwnerRenderer")) {
        reply.owner.name = readText(at(owner, "title"));
        reply.owner.id = json::string(
            at(at(item(at(at(owner, "title"), "runs"), 0), "navigationEndpoint"), "browseEndpoint"), "browseId");
        reply.owner.avatar = bestImage(at(at(owner, "thumbnail"), "thumbnails"), 176);
        reply.owner.subscribersText = readText(at(owner, "subscriberCountText"));
        reply.owner.verified = verifiedBadge(at(owner, "badges"));
    }
    V panels = at(doc->root(), "engagementPanels");
    for (std::size_t i = 0; i < count(panels); ++i) {
        V panel = at(item(panels, i), "engagementPanelSectionListRenderer");
        const std::string id = json::string(panel, "panelIdentifier");
        if (id != "engagement-panel-comments-section" && id != "comment-item-section") {
            continue;
        }
        V header = at(at(panel, "header"), "engagementPanelTitleHeaderRenderer");
        reply.commentsCountText = readText(at(header, "contextualInfo"));
        V sorts = at(first(at(header, "menu"), "sortFilterSubMenuRenderer"), "subMenuItems");
        reply.commentsTop = anyToken(item(sorts, 0));
        reply.commentsNewest = anyToken(item(sorts, 1));
        break;
    }
    // the chapters of the player's bar (the uploader's, else YouTube's own): kept in order of start, from 0
    V bar = at(at(at(at(at(at(doc->root(), "playerOverlays"), "playerOverlayRenderer"), "decoratedPlayerBarRenderer"),
                     "decoratedPlayerBarRenderer"),
                  "playerBar"),
               "multiMarkersPlayerBarRenderer");
    V markers = at(bar, "markersMap");
    for (std::size_t m = 0; m < count(markers) && reply.chapters.empty(); ++m) {
        V list = at(at(item(markers, m), "value"), "chapters");
        for (std::size_t c = 0; c < count(list) && reply.chapters.size() < kMaxItems; ++c) {
            V chapter = at(item(list, c), "chapterRenderer");
            const std::int64_t startMs = json::integer(chapter, "timeRangeStartMillis", -1);
            Chapter parsed;
            parsed.title = readText(at(chapter, "title"));
            parsed.start = static_cast<double>(startMs) / 1000.0;
            if (startMs < 0 || (!reply.chapters.empty() && parsed.start <= reply.chapters.back().start)) {
                continue;  // out of order: left out
            }
            reply.chapters.push_back(std::move(parsed));
        }
    }
    if (reply.chapters.size() < 2 || reply.chapters.front().start > 0) {
        reply.chapters.clear();  // one chapter, or not from the start: none worth showing
    }
    readNextExtras(doc->root(), reply);
    // a live video's chat (not the replay of an ended one's)
    V chat = at(at(at(at(doc->root(), "contents"), "twoColumnWatchNextResults"), "conversationBar"), "liveChatRenderer");
    if (!json::boolean(chat, "isReplay", false)) {
        reply.liveChat = json::string(at(item(at(chat, "continuations"), 0), "reloadContinuationData"), "continuation");
    }
    return reply;
}

core::Result<ChatPage> parseLiveChat(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("live chat: not JSON");
    }
    V chat = at(at(doc->root(), "continuationContents"), "liveChatContinuation");
    if (chat == nullptr) {
        return badReply("live chat: no chat");
    }
    ChatPage page;
    V next = item(at(chat, "continuations"), 0);
    for (const char* kind : {"invalidationContinuationData", "timedContinuationData", "reloadContinuationData"}) {
        if (V data = at(next, kind)) {
            page.continuation = json::string(data, "continuation");
            page.waitMs = static_cast<int>(json::integer(data, "timeoutMs", 0));
            break;
        }
    }
    if (V send = first(at(chat, "actionPanel"), "sendLiveChatMessageEndpoint")) {
        page.sendParams = json::string(send, "params");
        page.sendLimit = boundedInt(json::integer(first(at(chat, "actionPanel"), "liveChatTextInputFieldRenderer"),
                                                  "maxCharacterLimit", 0),
                                    0, 10000, 0);
    }
    V actions = at(chat, "actions");
    for (std::size_t i = 0; i < count(actions); ++i) {
        V action = item(actions, i);
        if (V removed = at(action, "removeChatItemAction")) {
            const std::string id = json::string(removed, "targetItemId");
            if (!id.empty() && page.removed.size() < kMaxItems) {
                page.removed.push_back(id);
            }
            continue;
        }
        V entry = at(at(action, "addChatItemAction"), "item");
        V message = at(entry, "liveChatTextMessageRenderer");
        V paid = at(entry, "liveChatPaidMessageRenderer");
        V renderer = message != nullptr ? message : paid;
        if (renderer == nullptr || page.messages.size() >= kMaxItems) {
            continue;
        }
        ChatMessage parsed;
        parsed.id = json::string(renderer, "id");
        parsed.author = readText(at(renderer, "authorName"));
        parsed.text = readText(at(renderer, "message"));
        if (paid != nullptr) {
            parsed.amount = readText(at(paid, "purchaseAmountText"));
        }
        if (parsed.id.empty() || (parsed.text.empty() && parsed.amount.empty())) {
            continue;  // emoji only, or nothing to show
        }
        page.messages.push_back(std::move(parsed));
    }
    return page;
}

core::Result<PlayerReply> parsePlayer(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("player: not JSON");
    }
    V root = doc->root();
    PlayerReply reply;
    V status = at(root, "playabilityStatus");
    reply.playable = json::string(status, "status") == "OK";
    reply.reason = json::string(status, "reason");
    if (reply.reason.empty()) {
        reply.reason = readText(at(at(at(status, "errorScreen"), "playerErrorMessageRenderer"), "subreason"));
    }
    reply.botCheck = json::string(status, "status") == "LOGIN_REQUIRED" && !reply.reason.empty() &&
                     at(status, "desktopLegacyAgeGateReason") == nullptr && at(status, "messages") == nullptr &&
                     at(status, "errorScreen") == nullptr;
    reply.ageGate = json::string(status, "status") == "LOGIN_REQUIRED" && at(status, "desktopLegacyAgeGateReason") != nullptr;
    V details = at(root, "videoDetails");
    reply.title = json::string(details, "title");
    reply.description = core::cleanUtf8(json::string(details, "shortDescription"), kMaxDescription);
    reply.channelId = json::string(details, "channelId");
    reply.durationSeconds = static_cast<int>(boundedNumber(json::string(details, "lengthSeconds"), kMaxSeconds));
    reply.live = json::boolean(details, "isLive", false);
    V streaming = at(root, "streamingData");
    for (const char* list : {"formats", "adaptiveFormats"}) {
        V formats = at(streaming, list);
        for (std::size_t i = 0; i < count(formats) && reply.formats.size() < kMaxItems; ++i) {
            V entry = item(formats, i);
            Format format;
            format.url = https(json::string(entry, "url"));
            if (format.url.empty()) {
                continue;  // a signature to decipher: not used
            }
            format.itag = static_cast<int>(json::integer(entry, "itag", 0));
            format.height = static_cast<int>(json::integer(entry, "height", 0));
            format.mimeType = json::string(entry, "mimeType");
            format.contentLength = boundedNumber(json::string(entry, "contentLength"), kMaxBytes);
            V track = at(entry, "audioTrack");
            format.defaultAudio = json::boolean(track, "audioIsDefault", true);
            format.audioTrackId = json::string(track, "id");
            format.audioTrackName = json::string(track, "displayName");
            format.drc = json::boolean(entry, "isDrc", false);
            format.width = boundedInt(json::integer(entry, "width", 0), 0, 100000, 0);
            format.fps = boundedInt(json::integer(entry, "fps", 0), 0, 1000, 0);
            format.bitrate = boundedInt(json::integer(entry, "bitrate", 0), 0, 2000000000, 0);
            format.qualityLabel = json::string(entry, "qualityLabel");
            const std::string transfer = json::string(at(entry, "colorInfo"), "transferCharacteristics");
            format.hdr = transfer == "COLOR_TRANSFER_CHARACTERISTICS_SMPTEST2084" ||
                         transfer == "COLOR_TRANSFER_CHARACTERISTICS_ARIB_STD_B67" ||
                         format.qualityLabel.find("HDR") != std::string::npos;
            reply.formats.push_back(std::move(format));
        }
    }
    reply.hls = https(json::string(streaming, "hlsManifestUrl"));
    reply.storyboardSpec = json::string(at(at(root, "storyboards"), "playerStoryboardSpecRenderer"), "spec");
    V tracks = at(at(at(root, "captions"), "playerCaptionsTracklistRenderer"), "captionTracks");
    for (std::size_t i = 0; i < count(tracks) && reply.captions.size() < kMaxItems; ++i) {
        V entry = item(tracks, i);
        CaptionTrack track;
        track.url = https(json::string(entry, "baseUrl"));
        track.language = json::string(entry, "languageCode");
        track.name = readText(at(entry, "name"));
        track.automatic = json::string(entry, "kind") == "asr";
        if (!track.url.empty()) {
            reply.captions.push_back(std::move(track));
        }
    }
    return reply;
}

namespace {

bool channelId(const std::string& id) {
    if (id.size() != 24 || id.compare(0, 2, "UC") != 0) {
        return false;
    }
    for (char c : id) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) {
            return false;
        }
    }
    return true;
}

}  // namespace

core::Result<std::vector<Channel>> parseChannelTiles(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("channels: not JSON");
    }
    std::vector<Channel> channels;
    forEach(doc->root(), "tileRenderer", [&](V tile) {
        if (json::string(tile, "contentType") != "TILE_CONTENT_TYPE_CHANNEL" || channels.size() >= 2000) {
            return;
        }
        Channel channel;
        channel.id = json::string(tile, "contentId");
        if (!channelId(channel.id)) {
            return;
        }
        V meta = at(at(tile, "metadata"), "tileMetadataRenderer");
        channel.name = readText(at(meta, "title"));
        V lines = at(meta, "lines");
        for (std::size_t l = 0; l < count(lines) && l < 4; ++l) {
            const std::string part =
                readText(at(at(item(at(at(item(lines, l), "lineRenderer"), "items"), 0), "lineItemRenderer"), "text"));
            if (part.empty()) {
                continue;
            }
            if (part[0] == '@' && channel.handle.empty()) {
                channel.handle = part;
            } else if (channel.subscribersText.empty()) {
                channel.subscribersText = part;
            }
        }
        channel.avatar = bestImage(at(at(at(at(tile, "header"), "tileHeaderRenderer"), "thumbnail"), "thumbnails"));
        channels.push_back(std::move(channel));
    });
    return channels;
}

void orderByNewestVideo(std::vector<Channel>& channels, const std::vector<Video>& feed) {
    std::vector<Channel> front;
    for (const Video& video : feed) {
        const auto found = std::find_if(channels.begin(), channels.end(), [&](const Channel& c) {
            return !c.id.empty() && !video.channelId.empty() ? c.id == video.channelId
                                                             : !c.name.empty() && c.name == video.channelName;
        });
        if (found != channels.end()) {
            front.push_back(std::move(*found));
            channels.erase(found);
        }
    }
    channels.insert(channels.begin(), std::make_move_iterator(front.begin()), std::make_move_iterator(front.end()));
}

core::Result<VideoPage> parseTiles(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("feed: not JSON");
    }
    VideoPage page;
    forEach(doc->root(), "tileRenderer", [&](V tile) {
        const std::string type = json::string(tile, "contentType");
        if (type != "TILE_CONTENT_TYPE_VIDEO" && type != "TILE_CONTENT_TYPE_PLAYLIST") {
            return;
        }
        Video video;
        video.playlist = type == "TILE_CONTENT_TYPE_PLAYLIST";
        video.id = json::string(tile, "contentId");
        if (video.id.empty() && !video.playlist) {
            video.id = json::string(at(at(tile, "onSelectCommand"), "watchEndpoint"), "videoId");
        }
        if (video.id.empty() && video.playlist) {
            const std::string browse = json::string(at(at(tile, "onSelectCommand"), "browseEndpoint"), "browseId");
            video.id = browse.rfind("VL", 0) == 0 ? browse.substr(2) : std::string();
        }
        if (video.playlist && !browsablePlaylist(video.id)) {
            return;
        }
        V meta = at(at(tile, "metadata"), "tileMetadataRenderer");
        video.title = readText(at(meta, "title"));
        V lines = at(meta, "lines");
        for (std::size_t l = 0; l < count(lines) && l < 4; ++l) {
            V items = at(at(item(lines, l), "lineRenderer"), "items");
            for (std::size_t i = 0; i < count(items) && i < 8; ++i) {
                const std::string part = readText(at(at(item(items, i), "lineItemRenderer"), "text"));
                if (part.empty() || part == "\xE2\x80\xA2") {
                    continue;
                }
                if (l == 0 && video.channelName.empty()) {
                    video.channelName = part;
                } else if (l > 0 && video.playlist && video.publishedText.empty()) {  // "Mise à jour …"
                    video.publishedText = part;
                } else if (l > 0 && !video.playlist && video.viewsText.empty()) {
                    video.viewsText = part;
                } else if (l > 0 && !video.playlist && video.publishedText.empty()) {
                    video.publishedText = part;
                }
            }
        }
        V header = at(at(tile, "header"), "tileHeaderRenderer");
        video.thumbnail = jpegThumbnail(bestImage(at(at(header, "thumbnail"), "thumbnails")));
        forEach(at(header, "thumbnailOverlays"), "thumbnailOverlayTimeStatusRenderer", [&](V overlay) {
            if (json::string(overlay, "style") == "LIVE") {
                video.live = true;
            } else if (video.playlist) {
                video.videoCountText = readText(at(overlay, "text"));
            } else {
                video.durationText = readText(at(overlay, "text"));
                video.durationSeconds = parseDuration(video.durationText);
            }
        });
        forEach(at(header, "thumbnailOverlays"), "thumbnailOverlayResumePlaybackRenderer", [&](V overlay) {
            video.percentWatched = boundedInt(json::integer(overlay, "percentDurationWatched", -1), -1, 100, -1);
        });
        readTileMenu(tile, video);
        add(page, std::move(video));
    });
    // the page's own continuation (the list of rows), else the first one found
    for (const char* list : {"sectionListRenderer", "sectionListContinuation", "gridContinuation", "gridRenderer"}) {
        if (V section = first(doc->root(), list)) {
            page.continuation = json::string(at(item(at(section, "continuations"), 0), "nextContinuationData"),
                                             "continuation");
            if (!page.continuation.empty()) {
                break;
            }
        }
    }
    if (page.continuation.empty()) {
        if (V next = first(doc->root(), "nextContinuationData")) {
            page.continuation = json::string(next, "continuation");
        }
    }
    return page;
}

core::Result<std::vector<std::string>> parseSuggestions(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc || !yyjson_is_arr(doc->root())) {
        return badReply("suggestions: not a list");
    }
    std::vector<std::string> out;
    V list = item(doc->root(), 1);
    for (std::size_t i = 0; i < count(list) && out.size() < 20; ++i) {
        const std::string suggestion = json::textOf(item(item(list, i), 0));
        if (!suggestion.empty()) {
            out.push_back(suggestion);
        }
    }
    return out;
}

core::Result<std::vector<Segment>> parseSegments(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc || !yyjson_is_arr(doc->root())) {
        return badReply("segments: not a list");
    }
    std::vector<Segment> out;
    for (std::size_t i = 0; i < count(doc->root()) && out.size() < kMaxItems; ++i) {
        V entry = item(doc->root(), i);
        V range = at(entry, "segment");
        if (count(range) != 2 || !yyjson_is_num(item(range, 0)) || !yyjson_is_num(item(range, 1))) {
            continue;
        }
        Segment segment;
        segment.start = yyjson_get_num(item(range, 0));
        segment.end = yyjson_get_num(item(range, 1));
        segment.category = json::string(entry, "category");
        if (segment.end > segment.start && segment.start >= 0) {
            out.push_back(std::move(segment));
        }
    }
    return out;
}

std::string parseVisitorData(std::string_view text) {
    if (text.rfind(")]}'", 0) == 0) {
        text.remove_prefix(4);
    }
    const auto doc = parseJson(text);
    if (!doc) {
        return {};
    }
    V value = item(item(item(item(item(doc->root(), 0), 2), 0), 0), 13);
    return json::textOf(value);
}

std::string parseAccountName(std::string_view text) {
    const auto doc = parseJson(text);
    return doc ? readText(first(doc->root(), "accountName")) : std::string();
}

core::Result<PlayerReply> parseInvidious(std::string_view text, const std::string& instance) {
    const auto doc = parseJson(text);
    if (!doc || !yyjson_is_obj(doc->root())) {
        return badReply("invidious: not an object");
    }
    V root = doc->root();
    PlayerReply reply;
    reply.title = json::string(root, "title");
    reply.channelId = json::string(root, "authorId");
    reply.durationSeconds = boundedInt(json::integer(root, "lengthSeconds", 0), 0, kMaxSeconds, 0);
    reply.live = json::boolean(root, "liveNow", false);
    reply.hls = https(json::string(root, "hlsUrl"));
    for (const char* list : {"formatStreams", "adaptiveFormats"}) {
        V formats = at(root, list);
        for (std::size_t i = 0; i < count(formats) && reply.formats.size() < kMaxItems; ++i) {
            V entry = item(formats, i);
            Format format;
            format.url = https(json::string(entry, "url"));
            if (format.url.empty()) {
                continue;
            }
            V itag = at(entry, "itag");
            format.itag = yyjson_is_str(itag) ? leadingNumber(json::textOf(itag), 100000)
                                              : static_cast<int>(json::integer(entry, "itag", 0));
            format.mimeType = json::string(entry, "type");
            format.height = format.mimeType.rfind("audio/", 0) == 0
                                ? 0
                                : leadingNumber(json::string(entry, "resolution"), 100000);
            format.contentLength = boundedNumber(json::string(entry, "clen"), kMaxBytes);
            reply.formats.push_back(std::move(format));
        }
    }
    V captions = at(root, "captions");
    for (std::size_t i = 0; i < count(captions) && reply.captions.size() < kMaxItems; ++i) {
        V entry = item(captions, i);
        CaptionTrack track;
        const std::string url = json::string(entry, "url");
        track.url = url.rfind("/", 0) == 0 ? instance + url : https(url);
        track.language = json::string(entry, "language_code");
        track.name = json::string(entry, "label");
        if (!track.url.empty()) {
            reply.captions.push_back(std::move(track));
        }
    }
    reply.playable = !reply.formats.empty() || !reply.hls.empty();
    if (!reply.playable) {
        reply.reason = json::string(root, "error");
    }
    return reply;
}

core::Result<DeviceCode> parseDeviceCode(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("device code: not JSON");
    }
    DeviceCode code;
    code.deviceCode = json::string(doc->root(), "device_code");
    code.userCode = json::string(doc->root(), "user_code");
    code.verificationUrl = json::string(doc->root(), "verification_url");
    if (code.verificationUrl.empty()) {
        code.verificationUrl = json::string(doc->root(), "verification_uri");
    }
    code.interval = boundedInt(json::integer(doc->root(), "interval", 5), 1, 60, 5);
    code.expiresIn = boundedInt(json::integer(doc->root(), "expires_in", 1800), 1, 86400, 1800);
    if (code.deviceCode.empty() || code.userCode.empty()) {
        return badReply("device code: no code");
    }
    return code;
}

core::Result<Token> parseToken(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("token: not JSON");
    }
    Token token;
    const std::string error = json::string(doc->root(), "error");
    if (error == "authorization_pending" || error == "slow_down") {
        token.pending = true;
        token.slowDown = error == "slow_down";
        return token;
    }
    if (error == "invalid_grant" || error == "access_denied" || error == "expired_token") {
        return core::makeError(core::ErrorKind::Unauthorized, error);
    }
    if (!error.empty()) {
        return core::makeError(core::ErrorKind::Server, "token: " + error);
    }
    token.accessToken = json::string(doc->root(), "access_token");
    token.refreshToken = json::string(doc->root(), "refresh_token");
    token.expiresIn = boundedInt(json::integer(doc->root(), "expires_in", 0), 0, 86400, 0);
    if (token.accessToken.empty()) {
        return badReply("token: no access token");
    }
    return token;
}

core::Result<VideoPage> parseChannelPlaylists(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("channel playlists: not JSON");
    }
    VideoPage page;
    forEach(doc->root(), "lockupViewModel", [&](V lockup) {
        if (auto playlist = fromPlaylistLockup(lockup)) {
            add(page, std::move(*playlist));
        }
    });
    page.continuation = continuationOf(doc->root());
    return page;
}

namespace {

std::string commentAction(V command) {
    return json::string(first(command, "performCommentActionEndpoint"), "action");
}

std::string deleteCommentAction(V menu) {
    std::string action;
    forEachOf(menu, {"menuServiceItemRenderer", "menuNavigationItemRenderer", "listItemViewModel"},
              [&](const std::string&, V entry) {
        const std::string icon = json::string(at(entry, "icon"), "iconType");
        const std::string image = json::string(item(at(at(entry, "leadingImage"), "sources"), 0), "imageName");
        if (action.empty() && (icon == "DELETE" || image == "DELETE" || image == "TRASH_CAN")) {
            action = commentAction(entry);
        }
    });
    return action;
}

void readTvComments(V section, CommentPage& page) {
    V contents = at(section, "contents");
    for (std::size_t i = 0; i < count(contents) && page.items.size() < kMaxItems; ++i) {
        V entry = item(contents, i);
        V renderer = at(at(at(entry, "commentThreadRenderer"), "comment"), "commentRenderer");
        if (renderer == nullptr) {
            renderer = at(entry, "commentRenderer");
        }
        Comment comment;
        comment.id = json::string(renderer, "commentId");
        if (comment.id.empty()) {
            continue;
        }
        comment.author = readText(at(renderer, "authorText"));
        comment.avatar = bestImage(at(at(renderer, "authorThumbnail"), "thumbnails"), 88);
        comment.text = readText(at(renderer, "contentText"));
        comment.publishedText = readText(at(renderer, "publishedTimeText"));
        comment.likesText = readText(at(renderer, "voteCount"));
        comment.repliesContinuation = anyToken(at(renderer, "detailViewEndpoint"));
        if (json::integer(renderer, "replyCount", 0) > 0) {
            comment.repliesText = readText(at(renderer, "repliesCount"));
        } else {
            comment.repliesContinuation.clear();
        }
        comment.authorChannelId = firstChannelId(at(renderer, "authorEndpoint"));
        comment.authorIsOwner = json::boolean(renderer, "authorIsChannelOwner", false);
        comment.own = json::boolean(renderer, "isAuthor", false);
        comment.authorVerified = verifiedBadge(at(renderer, "authorBadges"));
        V pinned = at(at(renderer, "pinnedCommentBadge"), "pinnedCommentBadgeRenderer");
        comment.pinned = pinned != nullptr;
        comment.pinnedText = readText(at(pinned, "label"));
        const std::string vote = json::string(renderer, "voteStatus");
        comment.rating = vote == "LIKE" ? Rating::Like : vote == "DISLIKE" ? Rating::Dislike : Rating::None;
        V buttons = at(at(renderer, "actionButtons"), "commentActionButtonsRenderer");
        comment.hearted = json::boolean(at(at(buttons, "creatorHeart"), "creatorHeartRenderer"), "isHearted", false);
        V like = at(at(buttons, "likeButton"), "toggleButtonRenderer");
        V dislike = at(at(buttons, "dislikeButton"), "toggleButtonRenderer");
        comment.likeAction = commentAction(at(like, "defaultServiceEndpoint"));
        comment.unlikeAction = commentAction(at(like, "toggledServiceEndpoint"));
        comment.dislikeAction = commentAction(at(dislike, "defaultServiceEndpoint"));
        comment.undislikeAction = commentAction(at(dislike, "toggledServiceEndpoint"));
        comment.replyParams =
            json::string(first(at(buttons, "replyButton"), "createCommentReplyEndpoint"), "createReplyParams");
        comment.deleteAction = deleteCommentAction(at(renderer, "actionMenu"));
        page.items.push_back(std::move(comment));
    }
    page.continuation =
        json::string(at(item(at(section, "continuations"), 0), "nextContinuationData"), "continuation");
    if (V header = first(at(section, "header"), "commentsHeaderRenderer")) {
        page.countText = readText(at(header, "countText"));
        page.createParams =
            json::string(first(at(header, "createRenderer"), "createCommentEndpoint"), "createCommentParams");
    }
}

}  // namespace

core::Result<CommentPage> parseComments(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("comments: not JSON");
    }
    V root = doc->root();
    CommentPage page;
    if (V section = at(at(root, "continuationContents"), "itemSectionContinuation")) {
        readTvComments(section, page);
        return page;
    }
    // the texts are entities, found by the comment's key
    std::vector<std::pair<std::string, V>> entities;
    V mutations = at(at(at(root, "frameworkUpdates"), "entityBatchUpdate"), "mutations");
    for (std::size_t i = 0; i < count(mutations) && entities.size() < 4 * kMaxItems; ++i) {
        V mutation = item(mutations, i);
        if (V payload = at(at(mutation, "payload"), "commentEntityPayload")) {
            entities.emplace_back(json::string(mutation, "entityKey"), payload);
        }
        for (const char* kind : {"engagementToolbarStateEntityPayload", "engagementToolbarSurfaceEntityPayload"}) {
            if (V payload = at(at(mutation, "payload"), kind)) {
                entities.emplace_back(json::string(mutation, "entityKey"), payload);
            }
        }
    }
    auto entity = [&](const std::string& key) -> V {
        for (const auto& [k, v] : entities) {
            if (!key.empty() && k == key) {
                return v;
            }
        }
        return nullptr;
    };
    auto addComment = [&](V viewModel, V thread) {
        V payload = entity(json::string(viewModel, "commentKey"));
        if (payload == nullptr || page.items.size() >= kMaxItems) {
            return;
        }
        V properties = at(payload, "properties");
        V author = at(payload, "author");
        V toolbar = at(payload, "toolbar");
        Comment comment;
        comment.id = json::string(properties, "commentId");
        comment.text = readText(at(properties, "content"));
        comment.publishedText = json::string(properties, "publishedTime");
        comment.author = json::string(author, "displayName");
        comment.avatar = https(json::string(author, "avatarThumbnailUrl"));
        comment.likesText = json::string(toolbar, "likeCountNotliked");
        comment.repliesText = json::string(toolbar, "replyCount");
        if (thread != nullptr) {
            if (V more = first(at(thread, "replies"), "continuationItemRenderer")) {
                comment.repliesContinuation = continuationToken(more);
            }
        }
        if (comment.repliesContinuation.empty()) {
            comment.repliesText.clear();
        }
        comment.authorChannelId = json::string(author, "channelId");
        comment.authorIsOwner = json::boolean(author, "isCreator", false);
        comment.authorVerified = json::boolean(author, "isVerified", false) || json::boolean(author, "isArtist", false);
        comment.own = json::boolean(author, "isCurrentUser", false);
        comment.pinned = at(viewModel, "pinnedText") != nullptr;
        comment.pinnedText = readText(at(viewModel, "pinnedText"));
        V state = entity(json::string(viewModel, "toolbarStateKey"));
        comment.hearted = json::string(state, "heartState") == "TOOLBAR_HEART_STATE_HEARTED";
        const std::string liked = json::string(state, "likeState");
        comment.rating = liked == "TOOLBAR_LIKE_STATE_LIKED"      ? Rating::Like
                         : liked == "TOOLBAR_LIKE_STATE_DISLIKED" ? Rating::Dislike
                                                                  : Rating::None;
        V surface = entity(json::string(viewModel, "toolbarSurfaceKey"));
        comment.likeAction = commentAction(at(surface, "likeCommand"));
        comment.unlikeAction = commentAction(at(surface, "unlikeCommand"));
        comment.dislikeAction = commentAction(at(surface, "dislikeCommand"));
        comment.undislikeAction = commentAction(at(surface, "undislikeCommand"));
        comment.replyParams =
            json::string(first(at(surface, "replyCommand"), "createCommentReplyEndpoint"), "createReplyParams");
        comment.deleteAction = deleteCommentAction(at(surface, "menuCommand"));
        page.items.push_back(std::move(comment));
    };
    forEach(at(root, "onResponseReceivedEndpoints"), "continuationItems", [&](V list) {
        for (std::size_t i = 0; i < count(list); ++i) {
            V entry = item(list, i);
            if (V thread = at(entry, "commentThreadRenderer")) {
                addComment(at(at(thread, "commentViewModel"), "commentViewModel"), thread);
            } else if (V reply = at(entry, "commentViewModel")) {
                addComment(reply, nullptr);
            } else if (V more = at(entry, "continuationItemRenderer")) {
                page.continuation = continuationToken(more);
            } else if (V header = at(entry, "commentsHeaderRenderer")) {
                page.countText = readText(at(header, "commentsCount"));
                V sorts = at(first(at(header, "sortMenu"), "sortFilterSubMenuRenderer"), "subMenuItems");
                page.sortTop = anyToken(item(sorts, 0));
                page.sortNewest = anyToken(item(sorts, 1));
                page.createParams =
                    json::string(first(at(header, "createRenderer"), "createCommentEndpoint"), "createCommentParams");
            }
        }
    });
    return page;
}

core::Result<VideoState> parseVideoState(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("video state: not JSON");
    }
    VideoState state;
    if (V like = first(doc->root(), "likeButtonRenderer")) {
        const std::string status = json::string(like, "likeStatus");
        state.rating = status == "LIKE" ? Rating::Like : status == "DISLIKE" ? Rating::Dislike : Rating::None;
        state.likesText = readText(at(like, "likeCountText"));
    }
    if (V subscribe = first(doc->root(), "subscribeButtonRenderer")) {
        state.subscribed = json::boolean(subscribe, "subscribed");
        state.channelId = json::string(subscribe, "channelId");
    }
    if (V bell = first(doc->root(), "subscriptionNotificationToggleButtonRenderer")) {
        const std::int64_t current = json::integer(bell, "currentStateId", -1);
        V states = at(bell, "states");
        for (std::size_t i = 0; i < count(states) && i < 10; ++i) {
            V entry = item(states, i);
            V button = at(at(entry, "inlineMenuButton"), "buttonRenderer");
            const std::string kind = json::string(entry, "notificationState");
            BellChoice choice;
            choice.level = kind == "SUBSCRIPTION_NOTIFICATION_STATE_ALL"          ? BellLevel::All
                           : kind == "SUBSCRIPTION_NOTIFICATION_STATE_OCCASIONAL" ? BellLevel::Personalized
                           : kind == "SUBSCRIPTION_NOTIFICATION_STATE_OFF"        ? BellLevel::None
                                                                                  : BellLevel::Unknown;
            choice.label = readText(at(button, "text"));
            choice.params = json::string(
                at(at(button, "serviceEndpoint"), "modifyChannelNotificationPreferenceEndpoint"), "params");
            if (choice.level == BellLevel::Unknown || choice.params.empty()) {
                continue;
            }
            if (json::integer(entry, "stateId", -2) == current) {
                state.bell = choice.level;
            }
            state.bellChoices.push_back(std::move(choice));
        }
    }
    return state;
}

core::Result<std::vector<PlaylistChoice>> parseAddToPlaylist(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("playlists: not JSON");
    }
    std::vector<PlaylistChoice> choices;
    forEach(doc->root(), "playlistAddToOptionRenderer", [&](V option) {
        PlaylistChoice choice;
        choice.id = json::string(option, "playlistId");
        choice.title = readText(at(option, "title"));
        const std::string holds = json::string(option, "containsSelectedVideos");
        choice.contains = !holds.empty() && holds != "NONE";
        if (!choice.id.empty() && choices.size() < kMaxItems) {
            choices.push_back(std::move(choice));
        }
    });
    return choices;
}

core::Result<PlaybackTracking> parsePlaybackTracking(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc || !yyjson_is_obj(doc->root())) {
        return badReply("player: not an object");
    }
    V tracking = at(doc->root(), "playbackTracking");
    PlaybackTracking out;
    out.playbackUrl = json::string(at(tracking, "videostatsPlaybackUrl"), "baseUrl");
    out.watchtimeUrl = json::string(at(tracking, "videostatsWatchtimeUrl"), "baseUrl");
    if (out.playbackUrl.empty()) {
        // why: YouTube's own status and words (a refused player reply carries no reporting address)
        V status = at(doc->root(), "playabilityStatus");
        std::string reason = json::string(status, "reason");
        if (reason.empty()) {
            reason = readText(at(at(at(status, "errorScreen"), "playerErrorMessageRenderer"), "subreason"));
        }
        return core::makeError(core::ErrorKind::BadResponse,
                               "player: no playback tracking (" + json::string(status, "status") + ": " + reason + ")");
    }
    return out;
}

// DeArrow lists its submissions best first; the original title or thumbnail first means "keep YouTube's". A
// submission counts when a moderator locked it or its votes are not negative. ">" before a word only tells
// DeArrow's own formatter to leave it as written: removed.
core::Result<Branding> parseBranding(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc || !yyjson_is_obj(doc->root())) {
        return badReply("branding: not an object");
    }
    const auto trusted = [](V entry) {
        return json::boolean(entry, "locked", false) || json::integer(entry, "votes", -1) >= 0;
    };
    Branding branding;
    V titles = at(doc->root(), "titles");
    for (std::size_t i = 0; i < count(titles); ++i) {
        V entry = item(titles, i);
        if (!trusted(entry)) {
            continue;
        }
        if (!json::boolean(entry, "original", false)) {
            std::string title;
            for (char c : json::string(entry, "title")) {
                if (c != '>') {
                    title += c;
                }
            }
            branding.title = title;
        }
        break;
    }
    V thumbnails = at(doc->root(), "thumbnails");
    for (std::size_t i = 0; i < count(thumbnails); ++i) {
        V entry = item(thumbnails, i);
        if (!trusted(entry)) {
            continue;
        }
        if (!json::boolean(entry, "original", false)) {
            const double time = json::number(entry, "timestamp", -1);
            branding.thumbnailTime = time >= 0 && time < 1e7 ? time : -1;
        }
        break;
    }
    return branding;
}

core::Result<Votes> parseVotes(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc || !yyjson_is_obj(doc->root())) {
        return badReply("votes: not an object");
    }
    Votes votes;
    votes.likes = json::integer(doc->root(), "likes", -1);
    votes.dislikes = json::integer(doc->root(), "dislikes", -1);
    if (votes.likes < 0 || votes.dislikes < 0) {
        return badReply("votes: no counts");
    }
    return votes;
}

core::Result<TileMenu> parseTileMenu(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc || !yyjson_is_obj(doc->root())) {
        return badReply("tile menu: not an object");
    }
    return readMenu(at(doc->root(), "content"));
}

namespace {

std::string redirectTarget(const std::string& url) {
    const std::size_t at = url.find("/redirect?");
    if (at == std::string::npos) {
        return url;
    }
    std::size_t start = url.find('?', at);
    while (start != std::string::npos && url.compare(start + 1, 2, "q=") != 0) {
        start = url.find('&', start + 1);
    }
    if (start == std::string::npos) {
        return url;
    }
    std::string out;
    for (std::size_t i = start + 3; i < url.size() && url[i] != '&'; ++i) {
        const auto hex = [](char c) {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        };
        if (url[i] == '%' && i + 2 < url.size() && hex(url[i + 1]) >= 0 && hex(url[i + 2]) >= 0) {
            out += static_cast<char>(static_cast<unsigned char>(hex(url[i + 1]) * 16 + hex(url[i + 2])));
            i += 2;
        } else {
            out += url[i];
        }
    }
    return out.empty() ? url : core::cleanUtf8(out, 4096);
}

std::optional<Video> fromGridChannel(V renderer) {
    auto channel = fromChannelRenderer(renderer);
    if (channel) {
        const std::string url = json::string(
            at(at(renderer, "navigationEndpoint"), "browseEndpoint"), "canonicalBaseUrl");
        channel->channelName = url.rfind("/@", 0) == 0 ? url.substr(1) : std::string();
        channel->viewsText = readText(at(renderer, "subscriberCountText"));
        channel->videoCountText = readText(at(renderer, "videoCountText"));
    }
    return channel;
}

std::optional<Video> fromAnyItem(const std::string& key, V value) {
    if (key == "lockupViewModel") {
        auto video = fromLockup(value);
        return video ? video : fromPlaylistOrMix(value);
    }
    if (key == "shortsLockupViewModel") {
        return fromShortsLockup(value);
    }
    if (key == "gridChannelRenderer") {
        return fromGridChannel(value);
    }
    if (key == "channelRenderer") {
        return fromChannelRenderer(value);
    }
    if (key == "gameCardRenderer") {
        V details = at(at(value, "game"), "gameDetailsRenderer");
        Video game;
        game.id = firstChannelId(at(details, "endpoint"));
        game.title = readText(at(details, "title"));
        game.thumbnail = bestImage(at(at(details, "boxArt"), "thumbnails"));
        game.viewsText = readText(at(details, "liveViewersText"));
        game.isChannel = true;
        return game.id.empty() ? std::nullopt : std::optional<Video>(std::move(game));
    }
    auto video = fromVideoRenderer(value);
    if (video && video->channelName.empty()) {
        V byline = at(value, "shortBylineText");
        if (byline == nullptr) {
            byline = at(value, "bylineText");
        }
        video->channelName = readText(byline);
        video->channelId = firstChannelId(byline);
    }
    return video;
}

const std::set<std::string>& itemKeys() {
    static const std::set<std::string> keys{"lockupViewModel",     "videoRenderer",   "gridVideoRenderer",
                                            "compactVideoRenderer", "channelRenderer", "gridChannelRenderer",
                                            "shortsLockupViewModel", "videoCardRenderer", "gameCardRenderer"};
    return keys;
}

std::optional<Post> readPost(V renderer) {
    Post post;
    post.id = json::string(renderer, "postId");
    if (post.id.empty()) {
        return std::nullopt;
    }
    post.author = readText(at(renderer, "authorText"));
    post.channelId = firstChannelId(at(renderer, "authorEndpoint"));
    if (post.channelId.empty()) {
        post.channelId = firstChannelId(at(renderer, "authorText"));
    }
    post.avatar = bestImage(at(at(renderer, "authorThumbnail"), "thumbnails"), 176);
    post.text = readText(at(renderer, "contentText"));
    post.publishedText = readText(at(renderer, "publishedTimeText"));
    post.likesText = readText(at(renderer, "voteCount"));
    V buttons = at(at(renderer, "actionButtons"), "commentActionButtonsRenderer");
    V reply = at(at(buttons, "replyButton"), "buttonRenderer");
    post.commentsText = readText(at(reply, "text"));
    if (post.commentsText.empty()) {
        post.commentsText = json::string(at(reply, "accessibility"), "label");
    }
    V like = at(at(buttons, "likeButton"), "toggleButtonRenderer");
    post.likeAction = commentAction(at(like, "defaultServiceEndpoint"));
    post.unlikeAction = commentAction(at(like, "toggledServiceEndpoint"));
    const std::string vote = json::string(renderer, "voteStatus");
    post.rating = vote == "LIKE" ? Rating::Like : vote == "DISLIKE" ? Rating::Dislike : Rating::None;
    forEach(at(renderer, "publishedTimeText"), "browseEndpoint", [&](V browse) {
        if (json::string(browse, "browseId") == "FEpost_detail") {
            post.detailParams = json::string(browse, "params");
        }
    });
    V attachment = at(renderer, "backstageAttachment");
    forEach(attachment, "backstageImageRenderer", [&](V image) {
        const std::string url = bestImage(at(at(image, "image"), "thumbnails"), 1100);
        if (!url.empty() && post.images.size() < 20) {
            post.images.push_back(url);
        }
    });
    forEachOf(attachment, itemKeys(), [&](const std::string& key, V value) {
        if (auto video = fromAnyItem(key, value); video && post.attached.size() < 5) {
            post.attached.push_back(std::move(*video));
        }
    });
    V poll = at(attachment, "pollRenderer");
    V quiz = at(attachment, "quizRenderer");
    post.quiz = quiz != nullptr;
    V ballot = poll != nullptr ? poll : quiz;
    post.pollVotesText = readText(at(ballot, "totalVotes"));
    V choices = at(ballot, "choices");
    for (std::size_t i = 0; i < count(choices) && i < 20; ++i) {
        V entry = item(choices, i);
        PollChoice choice;
        choice.text = readText(at(entry, "text"));
        choice.image = bestImage(at(at(entry, "image"), "thumbnails"));
        choice.percentText = readText(at(entry, "votePercentageIfNotSelected"));
        choice.ratio = json::number(entry, "voteRatioIfNotSelected", -1);
        choice.correct = json::boolean(entry, "isCorrect", false);
        post.poll.push_back(std::move(choice));
    }
    return post;
}

std::optional<Post> readPostNode(const std::string& key, V node) {
    if (key != "sharedPostRenderer") {
        return readPost(node);
    }
    V original = at(at(node, "originalPost"), "backstagePostRenderer");
    auto post = readPost(original);
    if (!post) {
        return std::nullopt;
    }
    post->sharedAuthor = std::move(post->author);
    post->sharedText = std::move(post->text);
    post->id = json::string(node, "postId");
    post->author = readText(at(node, "displayName"));
    post->channelId = firstChannelId(at(node, "endpoint"));
    post->avatar = bestImage(at(at(node, "thumbnail"), "thumbnails"), 176);
    post->text = readText(at(node, "content"));
    post->publishedText = readText(at(node, "publishedTimeText"));
    post->detailParams =
        json::string(at(at(node, "navigationEndpoint"), "browseEndpoint"), "params");
    return post->id.empty() ? std::nullopt : post;
}

void readPosts(V root, std::vector<Post>& posts) {
    std::set<std::string> nested;
    forEach(root, "originalPost", [&](V original) {
        nested.insert(json::string(at(original, "backstagePostRenderer"), "postId"));
    });
    forEachOf(root, {"backstagePostRenderer", "postRenderer", "sharedPostRenderer"},
              [&](const std::string& key, V node) {
        if (posts.size() >= kMaxItems ||
            (key != "sharedPostRenderer" && nested.count(json::string(node, "postId")) != 0)) {
            return;
        }
        if (auto post = readPostNode(key, node)) {
            posts.push_back(std::move(*post));
        }
    });
}

std::vector<Section> readSections(V root) {
    std::vector<Section> sections;
    forEachOf(root, {"shelfRenderer", "richShelfRenderer", "reelShelfRenderer", "horizontalCardListRenderer"},
              [&](const std::string&, V shelf) {
        if (sections.size() >= 60) {
            return;
        }
        Section section;
        section.title = readText(at(shelf, "title"));
        V browse = at(at(shelf, "endpoint"), "browseEndpoint");
        if (V header = at(at(shelf, "header"), "richListHeaderRenderer")) {
            section.title = readText(at(header, "title"));
            browse = at(at(header, "endpoint"), "browseEndpoint");
        }
        section.browseId = json::string(browse, "browseId");
        section.params = json::string(browse, "params");
        VideoPage page;
        for (const char* holder : {"content", "contents", "items", "cards"}) {
            forEachOf(at(shelf, holder), itemKeys(), [&](const std::string& key, V value) {
                if (auto video = fromAnyItem(key, value)) {
                    add(page, std::move(*video));
                }
            });
            readPosts(at(shelf, holder), section.posts);
        }
        section.items = std::move(page.items);
        if (!section.items.empty() || !section.posts.empty()) {
            sections.push_back(std::move(section));
        }
    });
    return sections;
}

}  // namespace

core::Result<ChannelHome> parseChannelHome(std::string_view text) {
    auto page = parseChannel(text);
    if (!page.ok()) {
        return page.error();
    }
    const auto doc = parseJson(text);
    ChannelHome home;
    home.channel = std::move(page.value().channel);
    home.tabs = std::move(page.value().tabs);
    home.aboutContinuation = std::move(page.value().aboutContinuation);
    V contents = at(doc->root(), "contents");
    if (V player = first(contents, "channelVideoPlayerRenderer")) {
        Video video;
        video.id = json::string(player, "videoId");
        video.title = readText(at(player, "title"));
        video.channelName = home.channel.name;
        video.channelAvatar = home.channel.avatar;
        video.viewsText = readText(at(player, "viewCountText"));
        video.publishedText = readText(at(player, "publishedTimeText"));
        if (validVideoId(video.id)) {
            video.thumbnail = "https://i.ytimg.com/vi/" + video.id + "/hqdefault.jpg";
            home.featured.push_back(std::move(video));
        }
    }
    home.sections = readSections(contents);
    return home;
}

core::Result<ChannelAbout> parseChannelAbout(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("about: not JSON");
    }
    V view = first(doc->root(), "aboutChannelViewModel");
    if (view == nullptr) {
        return badReply("about: no channel");
    }
    ChannelAbout about;
    about.description = core::cleanUtf8(readText(at(view, "description")), kMaxDescription);
    about.country = readText(at(view, "country"));
    about.joinedText = readText(at(view, "joinedDateText"));
    about.viewsText = readText(at(view, "viewCountText"));
    about.subscribersText = readText(at(view, "subscriberCountText"));
    about.videosText = readText(at(view, "videoCountText"));
    about.url = json::string(view, "canonicalChannelUrl");
    V links = at(view, "links");
    for (std::size_t i = 0; i < count(links) && i < 50; ++i) {
        V entry = at(item(links, i), "channelExternalLinkViewModel");
        ChannelLink link;
        link.title = readText(at(entry, "title"));
        link.text = readText(at(entry, "link"));
        link.url = redirectTarget(json::string(first(at(entry, "link"), "urlEndpoint"), "url"));
        if (!link.text.empty() || !link.url.empty()) {
            about.links.push_back(std::move(link));
        }
    }
    return about;
}

core::Result<PostPage> parsePosts(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("posts: not JSON");
    }
    PostPage page;
    readPosts(doc->root(), page.items);
    page.continuation = continuationOf(doc->root());
    return page;
}

core::Result<PostDetail> parsePostDetail(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("post: not JSON");
    }
    std::vector<Post> posts;
    readPosts(at(doc->root(), "contents"), posts);
    if (posts.empty()) {
        return badReply("post: none");
    }
    PostDetail detail;
    detail.post = std::move(posts.front());
    forEach(at(doc->root(), "contents"), "itemSectionRenderer", [&](V section) {
        if (detail.commentsContinuation.empty() &&
            json::string(section, "sectionIdentifier") == "comment-item-section") {
            detail.commentsContinuation = anyToken(section);
        }
    });
    return detail;
}

core::Result<VideoPage> parseItems(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("page: not JSON");
    }
    VideoPage page;
    forEachOf(doc->root(), itemKeys(), [&](const std::string& key, V value) {
        if (auto video = fromAnyItem(key, value)) {
            add(page, std::move(*video));
        }
    });
    page.continuation = continuationOf(doc->root());
    return page;
}

core::Result<std::vector<TranscriptLine>> parseTranscriptPanel(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("transcript: not JSON");
    }
    std::map<long long, long long> ends;
    forEach(at(doc->root(), "frameworkUpdates"), "timedSyncDataList", [&](V list) {
        for (std::size_t i = 0; i < count(list) && ends.size() < json::kMaxArray; ++i) {
            V entry = item(list, i);
            const auto milliseconds = [&](const char* key) {
                V value = at(entry, key);
                return yyjson_is_str(value) ? boundedNumber(json::textOf(value), kMaxSeconds * 1000)
                                            : static_cast<long long>(json::integer(entry, key, 0));
            };
            const long long end = milliseconds("endTimeMs");
            if (end > 0) {
                ends[milliseconds("videoTimeMs")] = end;
            }
        }
    });
    std::vector<TranscriptLine> lines;
    V content = at(doc->root(), "content");
    forEach(content, "macroMarkersPanelItemViewModel", [&](V node) {
        if (lines.size() >= json::kMaxArray) {
            return;
        }
        TranscriptLine line;
        V entry = at(node, "item");
        if (V chapter = at(entry, "timelineChapterViewModel")) {
            line.text = readText(at(chapter, "title"));
            line.heading = true;
        } else {
            line.text = readText(at(first(entry, "transcriptSegmentViewModel"), "simpleText"));
        }
        line.start = json::number(first(at(node, "onTap"), "watchEndpoint"), "startTimeSeconds",
                                  parseDuration(json::string(at(entry, "timelineItemViewModel"), "timestamp")));
        lines.push_back(std::move(line));
    });
    for (TranscriptLine& line : lines) {
        const auto found = ends.find(static_cast<long long>(line.start * 1000.0 + 0.5));
        if (!line.heading && found != ends.end()) {
            line.end = static_cast<double>(found->second) / 1000.0;
        }
    }
    lines.erase(std::remove_if(lines.begin(), lines.end(), [](const TranscriptLine& line) { return line.text.empty(); }),
                lines.end());
    std::stable_sort(lines.begin(), lines.end(), [](const TranscriptLine& a, const TranscriptLine& b) {
        return a.start != b.start ? a.start < b.start : a.heading && !b.heading;
    });
    for (std::size_t i = 0; i + 1 < lines.size(); ++i) {
        if (!lines[i].heading && lines[i].end <= lines[i].start) {
            lines[i].end = lines[i + 1].start;
        }
    }
    if (lines.empty()) {
        return core::makeError(core::ErrorKind::NotFound, "transcript: none");
    }
    return lines;
}

core::Result<std::vector<TranscriptLine>> parseTimedText(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc || !yyjson_is_arr(at(doc->root(), "events"))) {
        return badReply("captions: not json3");
    }
    std::vector<TranscriptLine> lines;
    V events = at(doc->root(), "events");
    for (std::size_t i = 0; i < count(events) && lines.size() < json::kMaxArray; ++i) {
        V event = item(events, i);
        TranscriptLine line;
        V parts = at(event, "segs");
        for (std::size_t s = 0; s < count(parts); ++s) {
            line.text += json::string(item(parts, s), "utf8");
        }
        std::replace(line.text.begin(), line.text.end(), '\n', ' ');
        if (line.text.find_first_not_of(' ') == std::string::npos) {
            continue;
        }
        line.start = json::number(event, "tStartMs", 0) / 1000.0;
        line.end = line.start + json::number(event, "dDurationMs", 0) / 1000.0;
        if (!lines.empty() && lines.back().end > line.start) {
            lines.back().end = line.start;
        }
        lines.push_back(std::move(line));
    }
    return lines;
}

core::Result<VideoPage> parseRelatedMore(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("related: not JSON");
    }
    VideoPage page;
    forEachOf(doc->root(), {"lockupViewModel", "compactVideoRenderer"}, [&](const std::string& key, V value) {
        if (auto video = key == "lockupViewModel" ? fromLockup(value) : fromVideoRenderer(value)) {
            add(page, std::move(*video));
        }
    });
    page.continuation = continuationOf(doc->root());
    return page;
}

core::Result<ExplorePage> parseExplore(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("explore: not JSON");
    }
    ExplorePage page;
    page.title = json::string(at(at(doc->root(), "header"), "pageHeaderRenderer"), "pageTitle");
    readTabs(doc->root(), page.tabs);
    V contents = at(doc->root(), "contents");
    page.sections = readSections(contents);
    if (page.sections.empty()) {
        VideoPage flat;
        forEachOf(contents, itemKeys(), [&](const std::string& key, V value) {
            if (auto video = fromAnyItem(key, value)) {
                add(flat, std::move(*video));
            }
        });
        if (!flat.items.empty()) {
            Section section;
            section.items = std::move(flat.items);
            page.sections.push_back(std::move(section));
        }
    }
    page.continuation = continuationOf(contents);
    return page;
}

core::Result<HashtagPage> parseHashtag(std::string_view text) {
    auto videos = parseItems(text);
    if (!videos.ok()) {
        return videos.error();
    }
    const auto doc = parseJson(text);
    HashtagPage page;
    page.videos = std::move(videos.value());
    V header = at(at(doc->root(), "header"), "pageHeaderRenderer");
    page.title = json::string(header, "pageTitle");
    const auto rows = metadataRows(first(header, "contentMetadataViewModel"));
    page.infoText = rows.empty() ? std::string() : rows[0][0];
    return page;
}

core::Result<Mix> parseMix(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("mix: not JSON");
    }
    V list = at(at(at(at(doc->root(), "contents"), "twoColumnWatchNextResults"), "playlist"), "playlist");
    if (list == nullptr) {
        return core::makeError(core::ErrorKind::NotFound, "mix: none");
    }
    Mix mix;
    mix.id = json::string(list, "playlistId");
    mix.title = readText(at(list, "title"));
    mix.endless = json::boolean(list, "isInfinite", false);
    mix.currentIndex = boundedInt(json::integer(list, "currentIndex", 0), 0, 100000, 0);
    VideoPage page;
    forEach(at(list, "contents"), "playlistPanelVideoRenderer", [&](V value) {
        if (auto video = fromVideoRenderer(value)) {
            video->setVideoId = json::string(value, "playlistSetVideoId");
            add(page, std::move(*video));
        }
    });
    mix.items = std::move(page.items);
    return mix;
}

void adoptCommentActions(std::vector<Comment>& shown, const std::vector<Comment>& signedIn) {
    for (Comment& comment : shown) {
        for (const Comment& own : signedIn) {
            if (comment.id.empty() || own.id != comment.id) {
                continue;
            }
            comment.rating = own.rating;
            comment.own = comment.own || own.own;
            comment.likeAction = own.likeAction;
            comment.unlikeAction = own.unlikeAction;
            comment.dislikeAction = own.dislikeAction;
            comment.undislikeAction = own.undislikeAction;
            comment.deleteAction = own.deleteAction;
            comment.replyParams = own.replyParams;
            break;
        }
    }
}

core::Result<core::Unit> parseActionStatus(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc || !yyjson_is_obj(doc->root())) {
        return badReply("action: not an object");
    }
    V root = doc->root();
    std::string status = json::string(root, "status");
    if (status.empty()) {
        status = json::string(at(root, "actionResult"), "status");
    }
    if (status.empty()) {
        status = json::string(item(at(root, "actionResults"), 0), "status");
    }
    if (!status.empty() && status != "STATUS_SUCCEEDED") {
        return core::makeError(core::ErrorKind::BadResponse, "action: " + status);
    }
    return core::Unit{};
}

core::Result<std::string> parseCreatedPlaylist(std::string_view text) {
    const auto doc = parseJson(text);
    const std::string id = doc ? json::string(doc->root(), "playlistId") : std::string();
    if (id.empty()) {
        return badReply("playlist/create: no id");
    }
    return id;
}

core::Result<bool> parseHistoryPaused(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc) {
        return badReply("history: not JSON");
    }
    std::optional<bool> paused;
    forEachOf(doc->root(), {"toggleButtonRenderer", "buttonRenderer", "compactLinkRenderer"},
              [&](const std::string& key, V button) {
        if (paused) {
            return;
        }
        if (key == "toggleButtonRenderer") {
            const bool toggled = json::boolean(button, "isToggled", false);
            if (first(at(button, "defaultServiceEndpoint"), "pauseWatchHistoryEndpoint") != nullptr) {
                paused = toggled;
            } else if (first(at(button, "defaultServiceEndpoint"), "resumeWatchHistoryEndpoint") != nullptr) {
                paused = !toggled;
            }
        } else if (first(button, "resumeWatchHistoryEndpoint") != nullptr) {
            paused = true;
        } else if (first(button, "pauseWatchHistoryEndpoint") != nullptr) {
            paused = false;
        }
    });
    if (!paused) {
        return core::makeError(core::ErrorKind::NotFound, "history: no pause button");
    }
    return *paused;
}

core::Result<NotificationPage> parseNotifications(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc || !yyjson_is_obj(doc->root())) {
        return badReply("notifications: not an object");
    }
    NotificationPage page;
    forEach(doc->root(), "notificationRenderer", [&](V node) {
        if (page.items.size() >= kMaxItems) {
            return;
        }
        Notification entry;
        V id = at(node, "notificationId");
        entry.id = yyjson_is_str(id) ? json::textOf(id) : std::to_string(json::integer(node, "notificationId", 0));
        entry.text = readText(at(node, "shortMessage"));
        entry.sentText = readText(at(node, "sentTimeText"));
        entry.avatar = bestImage(at(at(node, "thumbnail"), "thumbnails"), 176);
        entry.thumbnail = jpegThumbnail(bestImage(at(at(node, "videoThumbnail"), "thumbnails")));
        entry.read = json::boolean(node, "read", false);
        V endpoint = at(node, "navigationEndpoint");
        entry.videoId = json::string(first(endpoint, "watchEndpoint"), "videoId");
        if (entry.videoId.empty()) {
            entry.videoId = json::string(first(endpoint, "reelWatchEndpoint"), "videoId");
        }
        entry.channelId = firstChannelId(endpoint);
        entry.hideToken = json::string(first(at(node, "contextualMenu"), "recordNotificationInteractionsEndpoint"),
                                       "serializedInteractionsRequest");
        if (!entry.text.empty()) {
            page.items.push_back(std::move(entry));
        }
    });
    if (V more = first(doc->root(), "continuationItemRenderer")) {
        page.continuation = json::string(first(more, "getNotificationMenuEndpoint"), "ctoken");
        if (page.continuation.empty()) {
            page.continuation = continuationToken(more);
        }
    }
    return page;
}

core::Result<int> parseUnseenCount(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc || !yyjson_is_obj(doc->root())) {
        return badReply("notifications: not an object");
    }
    V holder = at(doc->root(), "unseenCount") != nullptr
                   ? doc->root()
                   : first(doc->root(), "updateNotificationsUnseenCountAction");
    return boundedInt(json::integer(holder, "unseenCount", 0), 0, 1000000, 0);
}

core::Result<FeedbackReply> parseFeedback(std::string_view text) {
    const auto doc = parseJson(text);
    if (!doc || !yyjson_is_obj(doc->root())) {
        return badReply("feedback: not an object");
    }
    V response = item(at(doc->root(), "feedbackResponses"), 0);
    FeedbackReply reply;
    reply.processed = json::boolean(response, "isProcessed", false);
    V dialog = at(at(response, "followUpDialog"), "dismissalFollowUpRenderer");
    reply.prompt = readText(at(dialog, "dismissalReasonsPrompt"));
    V reasons = at(dialog, "reasons");
    for (std::size_t i = 0; i < count(reasons) && i < 20; ++i) {
        V reason = at(item(reasons, i), "dismissalReasonTextRenderer");
        FeedbackChoice choice{readText(at(reason, "text")),
                              json::string(at(at(reason, "feedback"), "feedbackEndpoint"), "feedbackToken")};
        if (!choice.title.empty() && !choice.token.empty()) {
            reply.reasons.push_back(std::move(choice));
        }
    }
    return reply;
}

}  // namespace playtube::youtube
