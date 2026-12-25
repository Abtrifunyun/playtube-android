#pragma once

#include <memory>
#include <string>
#include <vector>

#include "app/phone/kit.hpp"
#include "app/shell/session.hpp"
#include "youtube/models.hpp"

namespace playtube::app::phone {

class Thumb : public ui::Stack {
public:
    explicit Thumb(float radius);
    void show(AppSession& session, const youtube::Video& video, bool large);
    ui::ImageView* image() const { return image_; }

private:
    class Watched;
    ui::ImageView* image_;
    ui::Label* badge_;
    Watched* watched_;
};

class BigCard : public Tap {
public:
    explicit BigCard(AppSession& session);
    ~BigCard() override;
    void show(const youtube::Video& video);
    std::function<void()> onMenu;
    std::function<void()> onChannel;
    static float heightFor(float width);

protected:
    void layout(ui::TextMetrics& metrics) override;

private:
    AppSession& session_;
    std::shared_ptr<int> generation_ = std::make_shared<int>(0);
    Thumb* thumb_;
    Avatar* avatar_;
    ui::Label* title_;
    ui::Label* meta_;
    ui::Box* row_;
};

class SmallCard : public Tap {
public:
    explicit SmallCard(AppSession& session);
    void show(const youtube::Video& video);
    void setNote(const std::string& note);
    void setNumber(int number);
    void setPlaying(bool playing);
    std::function<void()> onMenu;
    static constexpr float kHeight = 172;

private:
    AppSession& session_;
    Thumb* thumb_;
    ui::Label* title_;
    ui::Label* channel_;
    ui::Label* meta_;
    IconTap* menu_;
};

class ShortCard : public Tap {
public:
    ShortCard();
    void show(const youtube::Video& video);
    std::function<void()> onMenu;

protected:
    void layout(ui::TextMetrics& metrics) override;

private:
    class Shade;
    ui::ImageView* image_;
    Shade* shade_;
    ui::Label* title_;
    ui::Label* views_;
};

class MiniCard : public Tap {
public:
    MiniCard(AppSession& session, const youtube::Video& video);
};

class ChannelCard : public Tap {
public:
    ChannelCard();
    void show(const youtube::Video& channel);
    static constexpr float kHeight = 172;

private:
    Avatar* avatar_;
    ui::Label* name_;
    ui::Label* meta_;
};

std::string cardMeta(const youtube::Video& video);

}  // namespace playtube::app::phone
