#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/phone/controls.hpp"
#include "app/phone/feed.hpp"
#include "app/phone/phone.hpp"
#include "app/phone/playback.hpp"
#include "app/shell/screen.hpp"
#include "ui/video_source.hpp"

namespace playtube::app::phone {

class Watch : public ShellScreen, public ui::VideoSource, public ControlsHost {
public:
    Watch(AppSession& session, PlayRequest request);
    ~Watch() override;

    static Watch* current();

    void open(PlayRequest request);
    void setMini(bool mini);
    bool mini() const { return mini_; }
    bool steady() const { return !mini_ && drop_ <= 0; }
    bool sounding() const { return playback_ && playback_->playing(); }
    void media(const std::string& command, double number);
    void setBackground(bool background);
    void setPictureInPicture(bool on);
    void sleepIn(int minutes);
    void sleepAtEnd();
    void geometryChanged();
    void queueChanged();

    void onShow() override;
    void onHide() override;
    bool renderVideo() override;
    platform::VideoLayer videoLayer() const override;
    bool playing() const override;
    bool underUi() const override { return !floatingPicture(); }

    Playback* playback() override { return playback_.get(); }
    AppSession& hostSession() override { return session_; }
    bool fullscreen() const override;
    void minimise() override { setMini(true); }
    void toggleFullscreen() override;
    void playPrevious() override;
    void playNext() override;
    bool hasPrevious() const override;
    bool hasNext() const override;
    void openSettings() override;
    void openCaptions() override;
    void openComments() override;
    void openDescription() override;
    void openMore() override;
    void openChapters() override;
    void setFill(bool fill) override;
    void dropBy(float delta) override;
    void dropEnd(float velocity) override;
    std::string nextTitle() const override;

    static constexpr float kMiniHeight = 116;

protected:
    void layout(ui::TextMetrics& metrics) override;

private:
    class Details;
    class MiniBar;
    class Page;
    struct Upcoming {
        youtube::Video video;
        Queue queue;
        std::size_t index = 0;
        bool waiting = false;
    };

    void wire();
    void infoChanged();
    void ended();
    void failed();
    void applyMode();
    void sendMedia();
    void sendPictureShape();
    void sendPlayback(bool force);
    std::optional<Upcoming> upcoming() const;
    void playUpcoming(const Upcoming& next);
    void showQueue();
    void chooseQuality();
    void chooseSpeed();
    void chooseAudio();
    void chooseSleep();
    void openTranscript();
    void openChat();
    void openPanel(const std::string& title, std::unique_ptr<ui::View> content);
    ui::Rect pageRect() const;
    ui::Rect miniRect() const;
    ui::Rect videoRect() const;
    float miniTop() const;
    bool floatingPicture() const { return mini_ || drop_ > 0; }

    std::unique_ptr<Playback> playback_;
    std::vector<PlayRequest> back_;
    Page* page_;
    Feed* feed_;
    Details* details_;
    Controls* controls_;
    MiniBar* bar_;
    ui::ImageView* poster_;
    bool mini_ = false;
    bool upright_ = false;
    bool background_ = false;
    bool pip_ = false;
    bool fill_ = false;
    bool pageShown_ = false;
    bool sleepAtEnd_ = false;
    bool nextCancelled_ = false;
    bool audioOnly_ = false;
    bool keepMini_ = false;
    bool noticed_ = false;
    float drop_ = 0;
    float shownDrop_ = -1;
    float aspect_ = 0;
    float gradual_ = 0;
    double nextAt_ = 0;
    double sleepAt_ = 0;
    double sentAt_ = 0;
    double downloadsAt_ = 0;
    unsigned downloads_ = 0;
    int sentState_ = -1;
    double sentPosition_ = 0;
    std::string sentTitle_;
};

}  // namespace playtube::app::phone
