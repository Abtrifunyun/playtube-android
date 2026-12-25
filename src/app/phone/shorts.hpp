#pragma once

#include <memory>
#include <string>
#include <vector>

#include "app/phone/kit.hpp"
#include "app/phone/phone.hpp"
#include "app/phone/playback.hpp"
#include "ui/video_source.hpp"

namespace playtube::app::phone {

class ShortsPage : public ShellScreen, public ui::VideoSource {
public:
    ShortsPage(AppSession& session, Queue queue, std::size_t index, bool tab);
    ~ShortsPage() override;

    static ShortsPage* active();

    void setActive(bool active);
    void suspend();
    void refresh();
    bool isTab() const { return tab_; }

    void onShow() override;
    void onHide() override;
    bool renderVideo() override;
    platform::VideoLayer videoLayer() const override;
    bool playing() const override { return playback_ && playback_->playing(); }

    bool onTap(ui::Point at) override;
    bool onLongPress(ui::Point at) override;
    void onLongPressEnd() override;
    bool acceptsDrag(bool horizontal, ui::Point at, float delta) override;
    void dragStart(ui::Point at) override;
    void dragMove(ui::Point at, ui::Point delta) override;
    void dragEnd(ui::Point velocity) override;
    void draw(NVGcontext* vg) const override;

protected:
    void layout(ui::TextMetrics& metrics) override;

private:
    class Strip;
    void load(bool more);
    void show(std::size_t index);
    void info();
    void settle(int direction);
    void prefetch();
    void comments();
    void seekTo(double seconds);
    float area() const;

    std::vector<youtube::Video> videos_;
    std::size_t index_ = 0;
    std::unique_ptr<Playback> playback_;
    ui::ImageView* before_;
    ui::ImageView* poster_;
    ui::ImageView* after_;
    ui::Box* overlay_;
    ui::Box* actions_;
    ui::Box* top_;
    IconTap* like_;
    IconTap* dislike_;
    ui::Label* likes_;
    ui::Label* dislikes_;
    Avatar* avatar_;
    ui::Label* channel_;
    Chip* subscribe_;
    ui::Label* title_;
    ui::Label* message_;
    Chip* retry_;
    Strip* strip_;
    bool tab_;
    bool active_ = false;
    bool loading_ = false;
    bool fast_ = false;
    bool moving_ = false;
    float offset_ = 0;
    float shownOffset_ = 0;
    double lastTapAt_ = -1000;
    double heartAt_ = -1000;
    double flashAt_ = -1000;
    ui::Point heart_;
    int round_ = 0;
    std::size_t visited_ = 0;
};

}  // namespace playtube::app::phone
