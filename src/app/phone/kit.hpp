#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ui/application.hpp"
#include "ui/box.hpp"
#include "ui/context.hpp"
#include "ui/image_view.hpp"
#include "ui/kinetic.hpp"
#include "ui/label.hpp"
#include "ui/scroll.hpp"
#include "ui/theme.hpp"
#include "ui/viewport.hpp"

namespace playtube::app::phone {

constexpr float kBarHeight = 86;
constexpr float kDockHeight = 90;
constexpr float kSide = 22;
constexpr float kMetaSize = 21;

void drawIcon(NVGcontext* vg, const std::string& name, float x, float y, float size, ui::Color color);
ui::FontStyle text(float size, ui::FontWeight weight = ui::FontWeight::Regular);
ui::Color faint();
ui::Color raised();
void toast(const std::string& message);
int columnsFor(float width, float wanted);
void setReserve(std::function<float()> reserve);

class Tap : public ui::Box {
public:
    explicit Tap(std::function<void()> press = {}, ui::Axis axis = ui::Axis::Row);
    std::function<void()> onPress;
    std::function<void()> onHold;
};

class IconTap : public ui::View {
public:
    IconTap(std::string icon, std::function<void()> press, float iconSize = 42, float box = 80);
    void setIcon(const std::string& icon);
    void setDot(bool dot);
    std::function<void()> onPress;
    std::function<void()> onHold;
    ui::Color color = ui::theme().text;
    ui::Color plate{0, 0, 0, 0};
    void draw(NVGcontext* vg) const override;

private:
    std::string icon_;
    float iconSize_;
    bool dot_ = false;
};

class IconPicture : public ui::View {
public:
    IconPicture(std::string icon, float size, ui::Color tint = ui::theme().text);
    void setIcon(const std::string& icon);
    ui::Color color;
    void draw(NVGcontext* vg) const override;

private:
    std::string icon_;
};

class Chip : public Tap {
public:
    Chip(const std::string& label, std::function<void()> press, const std::string& icon = {});
    void setSelected(bool selected);
    void setLabel(const std::string& label);
    void setIcon(const std::string& icon);
    bool selected() const { return selected_; }
    void paint(ui::Color back, ui::Color ink);

private:
    void refresh();
    ui::Label* label_ = nullptr;
    IconPicture* icon_ = nullptr;
    bool selected_ = false;
};

class HScroll : public ui::View {
public:
    HScroll();
    ui::Box* row() const { return row_; }
    ui::Size measure(ui::Size available, ui::TextMetrics& metrics) override;
    ui::Point contentOffset() const override { return {-offset_, 0}; }
    bool acceptsDrag(bool horizontal, ui::Point at, float delta) override;
    void dragStart(ui::Point at) override;
    void dragMove(ui::Point at, ui::Point delta) override;
    void dragEnd(ui::Point velocity) override;
    bool stopScroll() override { return kinetic_.stop(); }

protected:
    void layout(ui::TextMetrics& metrics) override;

private:
    bool shift(float delta);
    ui::Kinetic kinetic_{[this](float delta) { return shift(-delta); }};
    ui::Box* row_ = nullptr;
    float offset_ = 0;
    float content_ = 0;
};

class Avatar : public ui::View {
public:
    explicit Avatar(float size);
    void show(const std::string& name, const std::string& url);
    std::function<void()> onPress;
    void draw(NVGcontext* vg) const override;

private:
    std::string letter_;
    ui::ImageView* picture_;
    ui::Color plate_;
};

struct MenuItem {
    std::string icon;
    std::string title;
    std::function<void()> action;
    std::string note{};
    bool checked = false;
};

class MenuRow : public Tap {
public:
    MenuRow(const std::string& icon, const std::string& title, const std::string& note, std::function<void()> press);
    void setNote(const std::string& note);
    void setChecked(bool checked);
    void setSwitch(bool on);

private:
    class Mark;
    ui::Label* note_ = nullptr;
    Mark* mark_ = nullptr;
};

class SheetPanel;
void openSheet(const std::string& title, std::unique_ptr<ui::View> content, float maxPart = 0.78f,
               std::function<void()> closed = {}, bool dim = true);
void openMenu(const std::string& title, std::vector<MenuItem> items);
void openChoice(const std::string& title, const std::vector<std::string>& choices, int selected,
                std::function<void(int)> chosen);
void openConfirm(const std::string& title, const std::string& message, const std::string& yes,
                 std::function<void()> action);
void closeSheet();

class FlexList : public ui::View {
public:
    class Source {
    public:
        virtual ~Source() = default;
        virtual int count() = 0;
        virtual int kind(int index) = 0;
        virtual bool wide(int index) = 0;
        virtual float height(int index, float width, ui::TextMetrics& metrics) = 0;
        virtual std::unique_ptr<ui::View> create(int kind) = 0;
        virtual void bind(ui::View& view, int index) = 0;
    };

    FlexList();
    ~FlexList() override;
    void setSource(Source* source) { source_ = source; }
    void reload(bool toTop = false);
    void toTop();
    void toEnd();
    bool atEnd() const { return scroll_ >= limit() - 40; }
    float scrolled() const { return scroll_; }

    float cardWidth = 560;
    float columnGap = 0;
    float bottomRoom = 24;
    float topInset = 0;
    bool yieldsAtTop = false;
    bool reserve = false;
    std::function<void()> onRefresh;
    std::function<void()> onNearEnd;
    std::function<void(float)> onScroll;
    void setRefreshing(bool refreshing);

    ui::Point contentOffset() const override;
    bool acceptsDrag(bool horizontal, ui::Point at, float delta) override;
    void dragStart(ui::Point at) override;
    void dragMove(ui::Point at, ui::Point delta) override;
    void dragEnd(ui::Point velocity) override;
    bool stopScroll() override { return kinetic_.stop(); }
    void draw(NVGcontext* vg) const override;
    ui::View* viewAt(int index) const;

protected:
    void layout(ui::TextMetrics& metrics) override;

private:
    struct Placed {
        ui::Rect rect;
        int kind = 0;
    };
    struct Live {
        int index;
        int kind;
        ui::View* view;
    };
    struct Spare {
        int kind;
        std::unique_ptr<ui::View> view;
    };
    bool shift(float delta);
    float limit() const;
    void measureItems(ui::TextMetrics& metrics);
    void sync(ui::TextMetrics& metrics, bool rebind);

    ui::Kinetic kinetic_{[this](float delta) { return shift(-delta); }};
    Source* source_ = nullptr;
    std::vector<Placed> placed_;
    std::vector<Live> live_;
    std::vector<Spare> spares_;
    float content_ = 0;
    float scroll_ = 0;
    float pull_ = 0;
    bool refreshing_ = false;
    bool endWanted_ = false;
    bool stale_ = true;
    float laidWidth_ = -1;
    float laidHeight_ = -1;
    int nearEndAt_ = -1;
};

}  // namespace playtube::app::phone
