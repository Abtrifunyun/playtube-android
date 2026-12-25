#pragma once

#include <memory>
#include <string>
#include <vector>

#include "app/phone/feed.hpp"
#include "app/phone/kit.hpp"
#include "app/phone/phone.hpp"
#include "app/phone/shorts.hpp"

namespace playtube::app::phone {

class TopBar : public ui::Box {
public:
    explicit TopBar(AppSession& session, const std::string& title);
    void follow(float scroll);
    void refresh();
    float tall() const { return kBarHeight + ui::viewport().safe.top; }
    void draw(NVGcontext* vg) const override;

protected:
    void layout(ui::TextMetrics& metrics) override;

private:
    AppSession& session_;
    ui::Box* row_;
    IconTap* bell_;
    float last_ = 0;
    float hidden_ = 0;
};

class Dock : public ui::Box {
public:
    explicit Dock(AppSession& session);
    ~Dock() override;
    void select(MainTab tab);
    void refresh();
    void settle();
    void draw(NVGcontext* vg) const override;

private:
    class Item;
    AppSession& session_;
    std::vector<Item*> items_;
    MainTab tab_ = MainTab::Home;
};

class MainScreen : public ShellScreen {
public:
    explicit MainScreen(AppSession& session);
    ~MainScreen() override;
    static MainScreen* current();
    void select(MainTab tab);
    MainTab tab() const { return tab_; }
    ShortsPage* shorts() const { return shorts_; }
    void reload();
    void onShow() override;
    void onHide() override;

private:
    class HomeTab;
    class SubscriptionsTab;
    class YouTab;
    HomeTab* home_ = nullptr;
    ShortsPage* shorts_ = nullptr;
    SubscriptionsTab* subscriptions_ = nullptr;
    YouTab* you_ = nullptr;
    MainTab tab_ = MainTab::Home;
    bool shown_ = false;
};

}  // namespace playtube::app::phone
