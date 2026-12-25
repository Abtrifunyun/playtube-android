#include "app/phone/playback.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "app/phone/phone.hpp"
#include "app/shell/chrome.hpp"
#include "core/data_dir.hpp"
#include "core/file_io.hpp"
#include "core/log.hpp"
#include "core/utf.hpp"
#include "platform/android/bridge.hpp"
#include "platform/platform.hpp"
#include "player/seek.hpp"
#include "ui/context.hpp"
#include "ui/i18n.hpp"
#include "youtube/playback.hpp"

namespace playtube::app::phone {

namespace {

constexpr std::int64_t kSaveEveryMs = 20000;
constexpr int kPageTries = 3;

bool gIncognito = false;

player::RangeReader rangeReader(const net::HttpClient& http, const std::string& userAgent) {
    return [&http, userAgent](const std::string& url, std::int64_t first, std::int64_t last, std::string& out,
                              const core::CancelToken& cancel) {
        net::HttpRequest request;
        request.url = url;
        request.headers = {{"User-Agent", userAgent},
                           {"Range", "bytes=" + std::to_string(first) + "-" + std::to_string(last)}};
        request.timeoutMs = 12000;
        request.maxBodyBytes = static_cast<std::size_t>(last - first + 1) + 64 * 1024;
        auto reply = http.send(request, {}, cancel);
        if (!reply.ok() || reply.value().status != 206 ||
            reply.value().body.size() != static_cast<std::size_t>(last - first + 1)) {
            const long status = reply.ok() ? reply.value().status : 0;
            if (!cancel.cancelled()) {
                PF_LOG_WARN("player: a range did not come: %s",
                            reply.ok() ? std::to_string(status).c_str() : reply.error().message.c_str());
            }
            const bool refused = status == 403 || status == 404 || status == 410 || status == 416;
            return refused ? player::RangeRead::Refused : player::RangeRead::Failed;
        }
        out = std::move(reply.value().body);
        return player::RangeRead::Done;
    };
}

}  // namespace

struct Playback::Extras {
    core::Result<youtube::NextReply> next = core::makeError(core::ErrorKind::Cancelled, "");
    std::vector<youtube::Segment> segments;
    std::optional<youtube::VideoState> state;
    std::optional<youtube::Votes> votes;
};

const std::vector<double>& speeds() {
    static const std::vector<double> list{0.25, 0.5, 0.75, 1, 1.25, 1.5, 1.75, 2, 2.5, 3};
    return list;
}

bool incognito() { return gIncognito; }

void setIncognito(bool on) { gIncognito = on; }

int qualityLimit(const AppSession& session) {
    const Settings& settings = session.settings();
    if (settings.mobileHeight > 0 && settings.mobileHeight < settings.maxHeight && platform::bridge::ask("network") == "metered") {
        return settings.mobileHeight;
    }
    return settings.maxHeight;
}

std::string qualityName(int height) {
    if (height >= 4320) {
        return "4320p 8K";
    }
    if (height >= 2160) {
        return "2160p 4K";
    }
    return std::to_string(height) + "p";
}

std::string qualityName(const youtube::Quality& quality) {
    std::string name = qualityName(quality.height);
    if (quality.fps > 30) {
        name.insert(name.find('p') + 1, std::to_string(quality.fps));
    }
    return name;
}

std::vector<youtube::Quality> qualityMenu(const youtube::Streams& streams) {
    std::vector<youtube::Quality> menu;
    for (const youtube::VideoCodec codec : {youtube::VideoCodec::H264, youtube::VideoCodec::Vp9, youtube::VideoCodec::Av1}) {
        for (const youtube::Quality& quality : streams.qualities) {
            if (quality.codec != codec || quality.hdr) {
                continue;
            }
            const bool known = std::any_of(menu.begin(), menu.end(), [&](const youtube::Quality& other) {
                return other.height == quality.height && (other.fps > 30) == (quality.fps > 30);
            });
            if (!known) {
                menu.push_back(quality);
            }
        }
    }
    std::stable_sort(menu.begin(), menu.end(), [](const youtube::Quality& a, const youtube::Quality& b) {
        return a.height != b.height ? a.height > b.height : a.fps > b.fps;
    });
    return menu;
}

std::int64_t Playback::now() { return static_cast<std::int64_t>(ui::context().timeMs); }

template <typename T>
void Playback::run(std::function<T()> job, std::function<void(T)> done) {
    if (ui::Application* app = ui::Application::current()) {
        core::runAsync<T>(app->pool(), app->mainQueue(), std::move(job), std::move(done), token_);
    }
}

Playback::Playback(AppSession& session, PlayRequest request)
    : session_(session), request_(std::move(request)), maxHeight_(qualityLimit(session)) {
    session.news().opened(id());
    rememberPlayed(session.played(), id());
    speed_ = request_.shorts ? 1.0 : session.settings().speedPercent / 100.0;
    captionLanguage_ = session.settings().captionLanguage;
    loop_ = request_.shorts;
    if (request_.shorts) {
        maxHeight_ = std::min(maxHeight_, 1080);
    }
    if (request_.at >= 0) {
        position_ = request_.at;
    } else if (!request_.shorts) {
        if (const auto progress = session.progress().find(id())) {
            position_ = static_cast<double>(ProgressStore::resumeAt(*progress));
            resumedFrom_ = position_;
        }
    }
    if (!gIncognito && session.account().signedIn() && session.settings().watchHistory) {
        history_ = std::make_unique<WatchHistory>(session, id());
    }
}

Playback::~Playback() {
    token_.cancel();
    if (engine_) {
        record(true);
        const player::Engine::Stats stats = engine_->stats();
        PF_LOG_INFO("player: frames dropped %ld by the decoder, %ld at output; last conversion %.1f ms",
                    stats.decoderDrops, stats.outputDrops, stats.renderMs);
    }
    if (history_) {
        history_->flush();
    }
}

void Playback::begin() {
    if (begun_) {
        return;
    }
    begun_ = true;
    session_.stopLocalNews();
    start(position_);
}

void Playback::changed() {
    if (onInfo) {
        const auto run = onInfo;
        run();
    }
}

std::string Playback::title() const {
    return core::withoutEmoji(!streams_.title.empty() ? streams_.title : request_.video.title);
}

std::string Playback::channelId() const {
    if (!streams_.channelId.empty()) {
        return streams_.channelId;
    }
    return page_ && !page_->owner.id.empty() ? page_->owner.id : request_.video.channelId;
}

std::string Playback::channelName() const {
    return core::withoutEmoji(page_ && !page_->owner.name.empty() ? page_->owner.name : request_.video.channelName);
}

std::string Playback::channelAvatar() const {
    return page_ && !page_->owner.avatar.empty() ? page_->owner.avatar : request_.video.channelAvatar;
}

std::string Playback::thumbnail() const {
    return request_.video.thumbnail.empty() ? "https://i.ytimg.com/vi/" + id() + "/hqdefault.jpg"
                                            : request_.video.thumbnail;
}

double Playback::duration() const {
    if (state_.duration > 0) {
        return state_.duration;
    }
    return streams_.durationSeconds > 0 ? streams_.durationSeconds : request_.video.durationSeconds;
}

float Playback::aspect() const {
    if (frame_.width > 0 && frame_.height > 0) {
        return static_cast<float>(frame_.width) / static_cast<float>(frame_.height);
    }
    return request_.shorts || request_.video.isShort ? 9.0f / 16 : 16.0f / 9;
}

platform::VideoLayer Playback::picture() const {
    return {frame_.pixels.empty() ? nullptr : frame_.pixels.data(), frame_.width, frame_.height, false};
}

void Playback::start(double at) {
    frameShown_ = false;
    asking_ = true;
    ended_ = false;
    error_.reset();
    const unsigned generation = ++generation_;
    AppSession* shared = &session_;
    const std::string video = id();
    youtube::StreamPreference wanted;
    wanted.maxHeight = maxHeight_;
    wanted.codecs = {youtube::VideoCodec::H264, youtube::VideoCodec::Vp9, youtube::VideoCodec::Av1};
    wanted.preferHighFps = true;
    wanted.itag = itag_;
    const std::string invidious = session_.settings().invidious;
    const core::CancelToken cancel = token_;
    if (const auto files = session_.downloads().files(video)) {
        const auto d = session_.downloads().find(video);
        youtube::Streams local;
        local.video = files->video;
        local.audio = files->audio;
        local.client = "download";
        local.title = d ? d->title : std::string();
        local.channelId = d ? d->channelId : std::string();
        local.height = d ? d->height : 0;
        local.durationSeconds = d ? d->durationSeconds : 0;
        run<bool>([] { return true; },
                  [this, at, generation, local](bool) {
                      if (generation == generation_) {
                          onStreams(core::Result<youtube::Streams>(local), at);
                      }
                  });
    } else {
        run<core::Result<youtube::Streams>>(
            [shared, video, wanted, invidious, cancel] {
                return shared->youtube().streams(video, wanted, invidious, cancel);
            },
            [this, at, generation](core::Result<youtube::Streams> streams) {
                if (generation == generation_) {
                    onStreams(std::move(streams), at);
                }
            });
    }
    askExtras();
}

void Playback::askExtras() {
    if (extrasAsked_) {
        return;
    }
    extrasAsked_ = true;
    AppSession* shared = &session_;
    const std::string video = id();
    const core::CancelToken cancel = token_;
    const bool sponsor = session_.settings().sponsorBlock && !request_.shorts;
    const std::vector<std::string> categories = session_.settings().sponsorCategories;
    const bool signedIn = session_.account().signedIn();
    const bool dislikes = session_.settings().dislikes;
    run<Extras>(
        [shared, video, sponsor, categories, signedIn, dislikes, cancel] {
            Extras extras;
            extras.next = shared->youtube().next(video, cancel);
            if (dislikes) {
                auto votes = shared->youtube().votes(video, cancel);
                if (votes.ok()) {
                    extras.votes = votes.value();
                }
            }
            if (signedIn) {
                auto state = shared->signedIn<youtube::VideoState>(
                    [&](const std::string& token) { return shared->youtube().videoState(video, token, cancel); }, cancel);
                if (state.ok()) {
                    extras.state = std::move(state.value());
                } else {
                    PF_LOG_WARN("player: rating: %s", state.error().message.c_str());
                }
            }
            if (sponsor && !categories.empty()) {
                auto segments = shared->youtube().segments(video, categories, cancel);
                if (segments.ok()) {
                    extras.segments = std::move(segments.value());
                }
            }
            return extras;
        },
        [this](Extras extras) { onExtras(std::move(extras)); });
}

void Playback::onExtras(Extras extras) {
    segments_ = std::move(extras.segments);
    skipped_.assign(segments_.size(), false);
    votes_ = extras.votes;
    if (extras.state && !account_) {
        account_ = std::move(extras.state);
    }
    if (extras.next.ok()) {
        page_ = std::move(extras.next.value());
        remember();
    } else {
        ++pageTries_;
        pageRetryAt_ = now() + 5000;
        PF_LOG_WARN("player: the video page of %s did not come (%s)", id().c_str(), extras.next.error().message.c_str());
    }
    changed();
}

void Playback::askPage() {
    pageRetryAt_ = 0;
    AppSession* shared = &session_;
    const std::string video = id();
    const core::CancelToken cancel = token_;
    run<core::Result<youtube::NextReply>>(
        [shared, video, cancel] { return shared->youtube().next(video, cancel); },
        [this](core::Result<youtube::NextReply> next) {
            if (next.ok()) {
                page_ = std::move(next.value());
                remember();
                changed();
                return;
            }
            if (++pageTries_ < kPageTries) {
                pageRetryAt_ = now() + 5000 * pageTries_;
            }
        });
}

void Playback::remember() {
    if (gIncognito || ageRefused_ || (streams_.title.empty() && channelName().empty())) {
        return;
    }
    youtube::Video video = request_.video;
    video.title = title();
    video.channelName = channelName();
    video.channelId = channelId();
    if (video.thumbnail.empty()) {
        video.thumbnail = "https://i.ytimg.com/vi/" + id() + "/hqdefault.jpg";
    }
    if (streams_.durationSeconds > 0 && !streams_.live) {
        video.durationSeconds = streams_.durationSeconds;
        video.durationText = clockText(video.durationSeconds);
    }
    video.isShort = request_.shorts || video.isShort;
    session_.rememberWatched(video);
}

void Playback::onStreams(core::Result<youtube::Streams> streams, double at) {
    asking_ = false;
    if (!streams.ok()) {
        PF_LOG_WARN("player: %s: %s", id().c_str(), streams.error().message.c_str());
        if (streams.error().kind == core::ErrorKind::Blocked && blockedTries_ < 1 && pictureNeeded_) {
            ++blockedTries_;
            retryAt_ = now() + 2000;
            retryFrom_ = at;
            return;
        }
        fail(streams.error());
        return;
    }
    blockedTries_ = 0;
    streams_ = std::move(streams.value());
    if (history_) {
        history_->setLive(streams_.live);
    }
    PF_LOG_INFO("player: %s from %s, %dp%s", id().c_str(), streams_.client.c_str(), streams_.height,
                streams_.live ? " live" : "");
    remember();
    for (const youtube::AudioTrack& track : streams_.audioTracks) {
        if (!audioTrack_.empty() && track.id == audioTrack_) {
            streams_.audioTrack = track.id;
            streams_.audio = track.url;
        }
    }
    engine_.reset();
    player::EngineOptions options;
    options.hardwareDecoding = "mediacodec-copy";
    options.fontsDir = platform::resourceDir() + "/fonts";
    options.caFile = session_.caFile();
    options.userAgent = streams_.userAgent;
    options.subtitleScale = subtitleScale(session_.settings().subtitleSize) * 1.35;
    options.subtitleBackground = session_.settings().subtitleBackground;
    options.loop = loop_;
    if (!request_.shorts && !streams_.live && streams_.hls.empty() && streams_.client != "download" &&
        streams_.client != "Invidious") {
        options.readRange = rangeReader(session_.http(), streams_.userAgent);
    }
    engine_ = player::Engine::create(options, [] {});
    loadedAt_ = now();
    appliedCaption_.clear();
    state_ = {};
    if (!engine_) {
        fail(core::makeError(core::ErrorKind::BadResponse, "the player could not start"));
        return;
    }
    engine_->setSpeed(streams_.live ? 1.0 : speed_);
    engine_->setVolume(session_.settings().volume);
    if (!pictureNeeded_) {
        engine_->setPictureEnabled(false);
    }
    engine_->setPaused(pausedWanted_);
    if (!streams_.hls.empty()) {
        engine_->loadPlaylist(streams_.hls, streams_.live ? 0 : at);
    } else {
        engine_->load(streams_.video, streams_.live ? 0 : at, streams_.audio);
    }
    changed();
}

void Playback::onEvent(player::EngineEvent event) {
    switch (event) {
    case player::EngineEvent::FileLoaded:
        if (!captionLanguage_.empty() && !request_.shorts) {
            applyCaption();
        }
        if (!pictureNeeded_) {
            frameShown_ = true;
        }
        break;
    case player::EngineEvent::FirstFrame:
        PF_LOG_INFO("player: %s after %lld ms", engine_->describe().c_str(), static_cast<long long>(now() - loadedAt_));
        if (resumedFrom_ > 0 && !resumeTold_) {
            resumeTold_ = true;
            toast(ui::tr("player.resumed", {clockText(resumedFrom_)}));
        }
        changed();
        break;
    case player::EngineEvent::Seeked:
        break;
    case player::EngineEvent::EndOfFile:
        if (asking_ || cutShort()) {
            break;
        }
        position_ = duration();
        record(true);
        ended_ = true;
        changed();
        if (onEnded) {
            const auto run = onEnded;
            run();
        }
        break;
    case player::EngineEvent::Error:
        PF_LOG_WARN("player: %s: %s", id().c_str(), engine_->state().error.c_str());
        if (asking_) {
            break;
        }
        if (recoveries_ < 2) {
            ++recoveries_;
            session_.youtube().forgetStreams(id());
            start(position_);
            break;
        }
        fail(core::makeError(core::ErrorKind::Network, engine_->state().error));
        break;
    }
}

bool Playback::cutShort() {
    if (streams_.live || request_.shorts || !streamCutShort(position_, lastDuration_, -1)) {
        return false;
    }
    if (streamCutShort(position_, lastDuration_, lastCutAt_)) {
        PF_LOG_WARN("player: %s stopped at %s of %s: its stream was cut, starting again there", id().c_str(),
                    clockText(position_).c_str(), clockText(lastDuration_).c_str());
        lastCutAt_ = position_;
        session_.youtube().forgetStreams(id());
        engine_->setPaused(true);
        start(position_);
        return true;
    }
    const player::Engine::State state = engine_->state();
    if (!state.readFailed && !state.soundEnded) {
        return false;
    }
    fail(core::makeError(core::ErrorKind::Network, "the stream was cut"));
    return true;
}

bool Playback::render() {
    if (pageRetryAt_ > 0 && now() >= pageRetryAt_) {
        askPage();
    }
    if (retryAt_ > 0 && now() >= retryAt_) {
        retryAt_ = 0;
        PF_LOG_INFO("player: %s: asked again as a new visitor", id().c_str());
        session_.youtube().forgetBlocks();
        start(retryFrom_);
    }
    if (!engine_) {
        return false;
    }
    for (player::EngineEvent event : engine_->drainEvents()) {
        const player::Engine* before = engine_.get();
        onEvent(event);
        if (engine_.get() != before || !engine_) {
            return false;
        }
    }
    const bool fresh = engine_->renderIfDue(frame_);
    frameShown_ = frameShown_ || fresh;
    tick();
    return fresh;
}

void Playback::tick() {
    const std::int64_t t = now();
    if (pausedWanted_ && frameShown_ && pendingSeek_ < 0 && t - readAt_ < 120) {
        return;
    }
    readAt_ = t;
    state_ = engine_->state();
    if (frameShown_ && pendingSeek_ >= 0) {
        engine_->seekTo(pendingSeek_);
        position_ = pendingSeek_;
        pendingSeek_ = -1;
        seekedAt_ = t;
        return;
    }
    const bool gaveOut = (state_.readFailed && state_.loadedUntil <= state_.position + 1) || state_.soundEnded;
    if (gaveOut && !asking_ && !pausedWanted_ && !ended_ && !error_ && state_.position > 0 && t - seekedAt_ > 1500) {
        position_ = state_.position;
        if (cutShort()) {
            return;
        }
    }
    if (frameShown_ && state_.position > 0 && !ended_ && !asking_) {
        if (t - seekedAt_ > 250) {
            position_ = state_.position;
        }
        lastDuration_ = state_.duration;
        if (history_) {
            history_->update(state_.position, state_.paused);
        }
        if (t - savedAt_ > kSaveEveryMs) {
            savedAt_ = t;
            record(true);
        }
        skipSegment();
    }
}

void Playback::skipSegment() {
    if (streams_.live || pendingSeek_ >= 0) {
        return;
    }
    const auto index = youtube::segmentToSkip(state_.position, segments_, skipped_);
    if (!index) {
        return;
    }
    const youtube::Segment& segment = segments_[*index];
    skipped_[*index] = true;
    seek(segment.end);
    PF_LOG_INFO("player: %s segment skipped", segment.category.c_str());
    toast(ui::tr("player.skipped",
                 {ui::tr("settings.sponsor." + segment.category), clockText(segment.end - segment.start)}));
}

void Playback::record(bool save) {
    if (gIncognito || request_.shorts || streams_.live || lastDuration_ <= 0 || !frameShown_) {
        return;
    }
    session_.progress().set(id(), static_cast<std::int64_t>(position_), static_cast<std::int64_t>(lastDuration_),
                            session_.now());
    if (save) {
        session_.progress().save();
    }
}

void Playback::fail(const core::Error& error) {
    if (error.kind == core::ErrorKind::AgeRestricted) {
        ageRefused_ = true;
        session_.forgetWatched(id());
    }
    session_.youtube().forgetStreams(id());
    error_ = error;
    engine_.reset();
    changed();
    if (onFailed) {
        const auto run = onFailed;
        run();
    }
}

void Playback::setPaused(bool paused) {
    if (ended_ && !paused) {
        replay();
        return;
    }
    pausedWanted_ = paused;
    if (engine_) {
        const std::int64_t expiry = youtube::expiresAt(streams_);
        if (!paused && expiry > 0 && session_.now() >= expiry - 60) {
            session_.youtube().forgetStreams(id());
            start(position_);
            return;
        }
        engine_->setPaused(paused);
        state_.paused = paused;
        if (paused) {
            record(true);
        }
    }
    changed();
}

void Playback::seek(double seconds) {
    if (streams_.live) {
        return;
    }
    const double end = duration();
    const double target = std::clamp(seconds, 0.0, end > 1 ? end - 0.5 : std::max(0.0, seconds));
    if (ended_) {
        position_ = target;
        start(target);
        return;
    }
    position_ = target;
    seekedAt_ = now();
    if (engine_ && frameShown_) {
        engine_->seekTo(target);
        state_.position = target;
    } else {
        pendingSeek_ = target;
    }
    changed();
}

void Playback::retry() {
    recoveries_ = 0;
    blockedTries_ = 0;
    session_.youtube().forgetStreams(id());
    pageTries_ = 0;
    if (!page_) {
        extrasAsked_ = false;
    }
    start(position_);
    changed();
}

void Playback::replay() {
    ended_ = false;
    pausedWanted_ = false;
    position_ = 0;
    lastCutAt_ = -1;
    resumeTold_ = true;
    skipped_.assign(segments_.size(), false);
    const std::int64_t expiry = youtube::expiresAt(streams_);
    if (expiry > 0 && session_.now() >= expiry - 60) {
        session_.youtube().forgetStreams(id());
        start(0);
    } else if (!streams_.video.empty() || !streams_.hls.empty()) {
        ++generation_;
        frameShown_ = false;
        onStreams(core::Result<youtube::Streams>(streams_), 0);
    } else {
        start(0);
    }
    changed();
}

void Playback::setSpeed(double speed, bool keep) {
    if (keep) {
        speed_ = speed;
        session_.settings().speedPercent = static_cast<int>(speed * 100 + 0.5);
        session_.saveSettings();
    }
    if (engine_ && !streams_.live) {
        engine_->setSpeed(speed);
    }
}

void Playback::setHeight(int height, int itag) {
    maxHeight_ = height;
    itag_ = itag;
    if (streams_.client != "download") {
        start(position_);
    }
    changed();
}

void Playback::setQuality(const youtube::Quality& quality) {
    setHeight(quality.height, quality.itag);
}

void Playback::setAudioTrack(const std::string& track) {
    for (const youtube::AudioTrack& one : streams_.audioTracks) {
        if (one.id == track && one.id != streams_.audioTrack && engine_) {
            audioTrack_ = one.id;
            streams_.audioTrack = one.id;
            streams_.audio = one.url;
            frameShown_ = false;
            engine_->load(streams_.video, position_, streams_.audio);
            engine_->setSpeed(speed_);
        }
    }
    changed();
}

int Playback::captionIndex() const {
    if (captionLanguage_.empty()) {
        return -1;
    }
    const auto base = [](const std::string& tag) { return tag.substr(0, tag.find_first_of("-_")); };
    int close = -1;
    for (std::size_t i = 0; i < streams_.captions.size(); ++i) {
        if (streams_.captions[i].language == captionLanguage_) {
            return static_cast<int>(i);
        }
        if (close < 0 && base(streams_.captions[i].language) == base(captionLanguage_)) {
            close = static_cast<int>(i);
        }
    }
    return close;
}

void Playback::setCaption(const std::string& language) {
    captionLanguage_ = language;
    session_.settings().captionLanguage = language;
    session_.saveSettings();
    applyCaption();
    changed();
}

void Playback::applyCaption() {
    if (!engine_) {
        return;
    }
    const int index = captionIndex();
    if (index < 0) {
        engine_->setSubtitleTrack(0);
        return;
    }
    const youtube::CaptionTrack track = streams_.captions[static_cast<std::size_t>(index)];
    AppSession* shared = &session_;
    const std::string video = id();
    const std::string agent = streams_.userAgent;
    const core::CancelToken cancel = token_;
    const unsigned generation = generation_;
    const std::string wanted = track.language;
    run<std::string>(
        [shared, video, agent, track, cancel]() -> std::string {
            const auto folder = core::dataPath("captions");
            if (!folder || !core::makeDirs(*folder)) {
                return {};
            }
            const std::string path = *folder + "/" + video + "." + track.language + ".vtt";
            std::string known;
            if (core::readSmallFile(path, 8u << 20, known) == core::ReadStatus::Ok && known.size() > 20) {
                return path;
            }
            net::HttpRequest request;
            request.url = youtube::captionUrl(track);
            request.headers = {{"User-Agent", agent}};
            request.timeoutMs = 12000;
            request.maxBodyBytes = 8u << 20;
            auto reply = shared->http().send(request, {}, cancel);
            const long status = reply.ok() ? reply.value().status : 0;
            std::string body = status == 200 ? std::move(reply.value().body) : std::string();
            if (body.compare(0, 6, "WEBVTT") != 0) {
                PF_LOG_WARN("player: captions answered %ld, taking the transcript", status);
                auto lines = shared->youtube().transcript(video, cancel);
                if (!lines.ok() || lines.value().empty()) {
                    return {};
                }
                body = "WEBVTT\n\n";
                const auto stamp = [](double seconds) {
                    const auto ms = static_cast<long long>(seconds * 1000 + 0.5);
                    char text[40];
                    std::snprintf(text, sizeof(text), "%02lld:%02lld:%02lld.%03lld", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
                    return std::string(text);
                };
                const auto& all = lines.value();
                for (std::size_t i = 0; i < all.size(); ++i) {
                    if (all[i].heading) {
                        continue;
                    }
                    double end = all[i].end > all[i].start ? all[i].end : all[i].start + 4;
                    for (std::size_t n = i + 1; n < all.size(); ++n) {
                        if (!all[n].heading) {
                            end = std::min(end, std::max(all[n].start, all[i].start + 0.4));
                            break;
                        }
                    }
                    body += stamp(all[i].start) + " --> " + stamp(end) + "\n" + all[i].text + "\n\n";
                }
                if (!core::writeFileAtomic(path + ".tmp", body)) {
                    return {};
                }
                return path + ".tmp";
            }
            return core::writeFileAtomic(path, body) ? path : std::string();
        },
        [this, generation, wanted](std::string path) {
            if (generation != generation_ || !engine_ || captionLanguage_.empty() || captionIndex() < 0 ||
                streams_.captions[static_cast<std::size_t>(captionIndex())].language != wanted) {
                return;
            }
            if (path.empty()) {
                toast("Captions could not be loaded");
                return;
            }
            engine_->addSubtitle(path, true);
        });
}

void Playback::setLoop(bool loop) {
    loop_ = loop;
    if (engine_) {
        engine_->setLoop(loop);
    }
    changed();
}

void Playback::setPictureNeeded(bool needed) {
    if (pictureNeeded_ == needed) {
        return;
    }
    pictureNeeded_ = needed;
    if (engine_) {
        engine_->setPictureEnabled(needed);
    }
}

std::string Playback::stats() const {
    if (!engine_) {
        return "Loading";
    }
    const player::Engine::Stats stats = engine_->stats();
    char line[320];
    std::snprintf(line, sizeof(line), "Video ID  %s\nSource  %s\nPicture  %s\nBuffer  %.0f s\nDropped  %ld decoder, %ld output\nConversion  %.1f ms\nSpeed  %.2fx",
                  id().c_str(), streams_.client.c_str(), engine_->describe().c_str(),
                  std::max(0.0, state_.loadedUntil - state_.position), stats.decoderDrops, stats.outputDrops,
                  stats.renderMs, state_.speed);
    return line;
}

int Playback::chapterAt(double seconds) const {
    if (!page_) {
        return -1;
    }
    int found = -1;
    for (std::size_t i = 0; i < page_->chapters.size(); ++i) {
        if (page_->chapters[i].start <= seconds + 0.01) {
            found = static_cast<int>(i);
        }
    }
    return found;
}

std::string Playback::likesText() const {
    if (account_ && !account_->likesText.empty()) {
        return account_->likesText;
    }
    return votes_ ? compactCount(votes_->likes) : std::string();
}

bool Playback::subscribed() const {
    return session_.account().signedIn() ? account_ && account_->subscribed : session_.library().follows(channelId());
}

void Playback::rate(bool like) {
    if (ratingNow_ || !signedInOrAsk(session_, "Sign in to rate videos")) {
        return;
    }
    const youtube::Rating pressed = like ? youtube::Rating::Like : youtube::Rating::Dislike;
    const youtube::Rating before = rating();
    const youtube::Rating wanted = before == pressed ? youtube::Rating::None : pressed;
    ratingNow_ = true;
    if (!account_) {
        account_ = youtube::VideoState{};
    }
    account_->rating = wanted;
    changed();
    AppSession* shared = &session_;
    const std::string video = id();
    run<core::Result<core::Unit>>(
        [shared, video, wanted] {
            return shared->signedIn<core::Unit>(
                [&](const std::string& token) { return shared->youtube().rate(video, wanted, token); });
        },
        [this, before](core::Result<core::Unit> done) {
            ratingNow_ = false;
            if (!done.ok()) {
                account_->rating = before;
                toast(errorText(done.error()));
                changed();
            }
        });
}

void Playback::toggleSubscription() {
    const std::string channel = channelId();
    if (subscribingNow_ || channel.empty()) {
        return;
    }
    if (!session_.account().signedIn()) {
        const bool follow = !session_.library().follows(channel);
        session_.followLocally({channel, channelName(), channelAvatar()}, follow);
        toast(follow ? "Subscribed on this phone" : "Unsubscribed");
        changed();
        return;
    }
    const bool wanted = !subscribed();
    subscribingNow_ = true;
    AppSession* shared = &session_;
    run<core::Result<core::Unit>>(
        [shared, channel, wanted] {
            return shared->signedIn<core::Unit>(
                [&](const std::string& token) { return shared->youtube().setSubscribed(channel, wanted, token); });
        },
        [this, wanted](core::Result<core::Unit> done) {
            subscribingNow_ = false;
            if (!done.ok()) {
                toast(errorText(done.error()));
                return;
            }
            session_.dropKeptSubscriptions();
            if (!account_) {
                account_ = youtube::VideoState{};
            }
            account_->subscribed = wanted;
            toast(wanted ? "Subscribed" : "Unsubscribed");
            changed();
        });
}

void Playback::download() {
    youtube::Video video = request_.video;
    video.title = title();
    video.channelName = channelName();
    video.channelId = channelId();
    video.durationSeconds = static_cast<int>(duration());
    video.durationText = clockText(video.durationSeconds);
    downloadVideo(session_, video);
    changed();
}

}  // namespace playtube::app::phone
