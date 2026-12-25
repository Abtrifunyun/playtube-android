#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/phone/kit.hpp"
#include "app/phone/playback.hpp"
#include "app/shell/trickplay_preview.hpp"
#include "youtube/models.hpp"

namespace playtube::app::phone {

class SeekBar : public ui::View {
public:
    SeekBar();
    void set(double position, double duration, double loaded);
    void setMarks(const std::vector<youtube::Segment>& segments, std::vector<double> chapters);
    void setHeat(std::vector<float> heat);
    void setActive(bool active);
    bool scrubbing() const { return scrubbing_; }
    double target() const { return target_; }
    void scrubBy(double seconds);
    void scrubStart();
    void scrubEnd(bool apply);
    std::function<void(double)> onSeek;
    std::function<void()> onScrub;

    static constexpr float kHeight = 56;
    static constexpr float kTrackAt = 34;

    bool onTap(ui::Point at) override;
    bool acceptsDrag(bool horizontal, ui::Point at, float delta) override;
    void dragStart(ui::Point at) override;
    void dragMove(ui::Point at, ui::Point delta) override;
    void dragEnd(ui::Point velocity) override;
    void draw(NVGcontext* vg) const override;

private:
    double secondsAt(float x) const;
    double position_ = 0;
    double duration_ = 0;
    double loaded_ = 0;
    double target_ = 0;
    int drawnAt_ = -1;
    int drawnLoaded_ = -1;
    bool scrubbing_ = false;
    bool active_ = false;
    std::vector<youtube::Segment> segments_;
    std::vector<double> chapters_;
    std::vector<float> heat_;
};

class ControlsHost {
public:
    virtual ~ControlsHost() = default;
    virtual Playback* playback() = 0;
    virtual AppSession& hostSession() = 0;
    virtual bool fullscreen() const = 0;
    virtual void minimise() = 0;
    virtual void toggleFullscreen() = 0;
    virtual void playPrevious() = 0;
    virtual void playNext() = 0;
    virtual bool hasPrevious() const = 0;
    virtual bool hasNext() const = 0;
    virtual void openSettings() = 0;
    virtual void openCaptions() = 0;
    virtual void openComments() = 0;
    virtual void openDescription() = 0;
    virtual void openMore() = 0;
    virtual void openChapters() = 0;
    virtual void setFill(bool fill) = 0;
    virtual void dropBy(float delta) = 0;
    virtual void dropEnd(float velocity) = 0;
    virtual std::string nextTitle() const = 0;
};

class Controls : public ui::View {
public:
    explicit Controls(ControlsHost& host);
    void refresh();
    void tick();
    void show(bool shown);
    bool shown() const { return shown_; }
    void keep();
    void setLocked(bool locked);
    bool locked() const { return locked_; }
    void setMessage(const std::string& text, const std::string& button, std::function<void()> press);
    void setUpNext(int seconds);
    bool upNextShown() const { return upNext_; }
    void setPictureInPicture(bool on);
    void setStats(bool on) { stats_ = on; }
    bool statsShown() const { return stats_; }
    SeekBar* bar() const { return bar_; }

    bool onTap(ui::Point at) override;
    bool onLongPress(ui::Point at) override;
    void onLongPressEnd() override;
    bool onPinch(PinchPhase phase, float ratio) override;
    bool acceptsDrag(bool horizontal, ui::Point at, float delta) override;
    void dragStart(ui::Point at) override;
    void dragMove(ui::Point at, ui::Point delta) override;
    void dragEnd(ui::Point velocity) override;
    void draw(NVGcontext* vg) const override;

protected:
    void layout(ui::TextMetrics& metrics) override;

private:
    void applyShown();
    void jump(int direction);
    std::string timeText() const;

    ControlsHost& host_;
    ui::Box* top_;
    ui::Box* centre_;
    ui::Box* bottom_;
    ui::Box* actions_;
    ui::Box* notice_;
    ui::Label* noticeText_;
    Chip* noticeButton_;
    Chip* noticeCancel_;
    ui::Label* title_;
    ui::View* gap_;
    IconTap* down_;
    IconTap* autoplay_;
    IconTap* captions_;
    IconTap* settings_;
    IconTap* previous_;
    IconTap* play_;
    IconTap* next_;
    IconTap* full_;
    IconTap* unlock_;
    IconTap* lock_;
    Chip* time_;
    Chip* like_;
    Chip* dislike_;
    SeekBar* bar_;
    TrickplayPreview* preview_;
    std::function<void()> noticePress_;
    std::string storyboard_;
    bool shown_ = false;
    bool locked_ = false;
    bool pip_ = false;
    bool fast_ = false;
    bool stats_ = false;
    bool slide_ = false;
    bool dropping_ = false;
    bool upNext_ = false;
    double hideAt_ = 0;
    double lastTapAt_ = -1000;
    float lastTapX_ = 0;
    int jumpSide_ = 0;
    int jumpTotal_ = 0;
    double jumpUntil_ = 0;
    float pinch_ = 1;
    int shownSecond_ = -1;
    double lastSpin_ = 0;
};

}  // namespace playtube::app::phone
