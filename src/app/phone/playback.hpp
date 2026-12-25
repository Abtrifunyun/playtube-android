#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/shell/autoplay.hpp"
#include "app/shell/screens.hpp"
#include "app/shell/session.hpp"
#include "app/shell/watch_history.hpp"
#include "core/task.hpp"
#include "platform/video_layer.hpp"
#include "player/engine.hpp"
#include "youtube/models.hpp"
#include "youtube/streams.hpp"

namespace playtube::app::phone {

struct PlayRequest {
    youtube::Video video;
    Queue queue;
    std::size_t index = 0;
    double at = -1;
    bool shorts = false;
};

const std::vector<double>& speeds();
bool incognito();
void setIncognito(bool on);
int qualityLimit(const AppSession& session);
std::string qualityName(int height);
std::string qualityName(const youtube::Quality& quality);
std::vector<youtube::Quality> qualityMenu(const youtube::Streams& streams);

class Playback {
public:
    Playback(AppSession& session, PlayRequest request);
    ~Playback();
    Playback(const Playback&) = delete;
    Playback& operator=(const Playback&) = delete;

    std::function<void()> onInfo;
    std::function<void()> onEnded;
    std::function<void()> onFailed;

    void begin();
    bool render();
    platform::VideoLayer picture() const;
    bool hasPicture() const { return !frame_.pixels.empty(); }
    float aspect() const;

    const PlayRequest& request() const { return request_; }
    const std::string& id() const { return request_.video.id; }
    std::string title() const;
    std::string channelId() const;
    std::string channelName() const;
    std::string channelAvatar() const;
    std::string thumbnail() const;

    const player::Engine::State& state() const { return state_; }
    double position() const { return position_; }
    double duration() const;
    bool live() const { return streams_.live; }
    bool started() const { return frameShown_; }
    bool ready() const { return engine_ != nullptr; }
    bool paused() const { return pausedWanted_; }
    bool playing() const { return begun_ && !pausedWanted_ && !ended_ && !error_; }
    bool buffering() const { return !error_ && !ended_ && (!frameShown_ || state_.buffering); }
    bool ended() const { return ended_; }
    const std::optional<core::Error>& error() const { return error_; }

    void setPaused(bool paused);
    void seek(double seconds);
    void retry();
    void replay();
    void setSpeed(double speed, bool keep = true);
    double speed() const { return speed_; }
    void setHeight(int height, int itag = 0);
    void setQuality(const youtube::Quality& quality);
    int height() const { return maxHeight_; }
    void setAudioTrack(const std::string& id);
    void setCaption(const std::string& language);
    int captionIndex() const;
    void setLoop(bool loop);
    void setQueue(Queue queue, std::size_t index) {
        request_.queue = std::move(queue);
        request_.index = index;
    }
    bool loop() const { return loop_; }
    void setPictureNeeded(bool needed);
    std::string stats() const;

    const youtube::Streams& streams() const { return streams_; }
    const std::optional<youtube::NextReply>& page() const { return page_; }
    const std::optional<youtube::Votes>& votes() const { return votes_; }
    const std::vector<youtube::Segment>& segments() const { return segments_; }
    int chapterAt(double seconds) const;

    youtube::Rating rating() const { return account_ ? account_->rating : youtube::Rating::None; }
    std::string likesText() const;
    bool subscribed() const;
    void rate(bool like);
    void toggleSubscription();
    void download();

private:
    struct Extras;
    void start(double at);
    void onStreams(core::Result<youtube::Streams> streams, double at);
    void onExtras(Extras extras);
    void askPage();
    void askExtras();
    void onEvent(player::EngineEvent event);
    bool cutShort();
    void tick();
    void skipSegment();
    void applyCaption();
    void record(bool save);
    void remember();
    void fail(const core::Error& error);
    void changed();
    template <typename T>
    void run(std::function<T()> job, std::function<void(T)> done);
    static std::int64_t now();

    AppSession& session_;
    PlayRequest request_;
    core::CancelToken token_;
    std::unique_ptr<player::Engine> engine_;
    std::unique_ptr<WatchHistory> history_;
    player::VideoFrame frame_;
    player::Engine::State state_;
    youtube::Streams streams_;
    std::optional<youtube::NextReply> page_;
    std::optional<youtube::VideoState> account_;
    std::optional<youtube::Votes> votes_;
    std::optional<core::Error> error_;
    std::vector<youtube::Segment> segments_;
    std::vector<bool> skipped_;
    std::string captionLanguage_;
    std::string audioTrack_;
    std::string appliedCaption_;
    double speed_ = 1;
    double position_ = 0;
    double lastDuration_ = 0;
    double lastCutAt_ = -1;
    double pendingSeek_ = -1;
    double resumedFrom_ = 0;
    int maxHeight_ = 1080;
    int itag_ = 0;
    int pageTries_ = 0;
    int recoveries_ = 0;
    int blockedTries_ = 0;
    std::int64_t retryAt_ = 0;
    std::int64_t readAt_ = 0;
    double retryFrom_ = 0;
    std::int64_t pageRetryAt_ = 0;
    std::int64_t savedAt_ = 0;
    std::int64_t loadedAt_ = 0;
    std::int64_t seekedAt_ = 0;
    unsigned generation_ = 0;
    bool begun_ = false;
    bool extrasAsked_ = false;
    bool frameShown_ = false;
    bool asking_ = false;
    bool ended_ = false;
    bool pausedWanted_ = false;
    bool loop_ = false;
    bool pictureNeeded_ = true;
    bool ratingNow_ = false;
    bool subscribingNow_ = false;
    bool resumeTold_ = false;
    bool ageRefused_ = false;
};

}  // namespace playtube::app::phone
