#include "app/phone/phone.hpp"

#include <algorithm>
#include <cstdio>
#include <utility>

#include "app/phone/main_screen.hpp"
#include "app/phone/search.hpp"
#include "app/phone/shorts.hpp"
#include "app/phone/watch.hpp"
#include "core/log.hpp"
#include "platform/android/bridge.hpp"
#include "platform/platform.hpp"
#include "ui/theme.hpp"

namespace playtube::app::phone {

namespace bridge = platform::bridge;

namespace {

ui::Insets gInsets;
bool gFront = true;
bool gPip = false;
bool gHeld = false;
int gBars = -1;
bool gInsetsChanged = false;
bool gLight = false;
double gWatched = 0;
std::string gPendingLink;
bool gReady = false;

bool lightLook(const AppSession& session) {
    const std::string& look = session.settings().look;
    return look == "light" || (look == "system" && bridge::ask("look") == "light");
}

void paint(bool light) {
    gLight = light;
    ui::Theme& theme = ui::mutableTheme();
    if (light) {
        theme.background = {0xFF, 0xFF, 0xFF, 0xFF};
        theme.surface = {0xF2, 0xF2, 0xF2, 0xFF};
        theme.surfaceRaised = {0xFF, 0xFF, 0xFF, 0xFF};
        theme.surfaceFocused = {0xE4, 0xE4, 0xE6, 0xFF};
        theme.text = {0x0F, 0x0F, 0x0F, 0xFF};
        theme.textSecondary = {0x60, 0x60, 0x60, 0xFF};
        theme.control = {0xF2, 0xF2, 0xF2, 0xFF};
        theme.accent = {0x0F, 0x0F, 0x0F, 0xFF};
        theme.onAccent = {0xFF, 0xFF, 0xFF, 0xFF};
        theme.controlFocused = theme.accent;
    } else {
        theme.background = {0x0F, 0x0F, 0x0F, 0xFF};
        theme.surface = {0x1B, 0x1B, 0x1D, 0xFF};
        theme.surfaceRaised = {0x23, 0x23, 0x25, 0xFF};
        theme.surfaceFocused = {0x32, 0x32, 0x36, 0xFF};
        theme.text = {0xF4, 0xF4, 0xF6, 0xFF};
        theme.textSecondary = {0xAA, 0xAB, 0xB2, 0xFF};
        theme.control = {0x27, 0x27, 0x2A, 0xFF};
        theme.accent = {0xFF, 0xFF, 0xFF, 0xFF};
        theme.onAccent = {0x0A, 0x0A, 0x0C, 0xFF};
        theme.controlFocused = theme.accent;
    }
    theme.marginSide = 28;
    theme.fontBody = 25;
}

void openWhenReady(AppSession& session, const std::string& link) {
    if (link == "tab:search") {
        openSearchPage(session);
    } else if (link == "tab:shorts") {
        minimizePlayer();
        openMainTab(MainTab::Shorts);
    } else if (link == "tab:subscriptions") {
        minimizePlayer();
        openMainTab(MainTab::Subscriptions);
    } else if (link == "tab:downloads") {
        minimizePlayer();
        openDownloadsPage(session);
    } else {
        openLink(session, link);
    }
}

}  // namespace

ui::Insets windowInsets() { return gInsets; }

bool insetsChanged() { return std::exchange(gInsetsChanged, false); }

float dockHeight() { return kDockHeight + ui::viewport().safe.bottom; }

bool dockWanted() {
    const ui::Application* app = ui::Application::current();
    return app != nullptr && MainScreen::current() != nullptr && (dynamic_cast<const Page*>(app->top()) != nullptr || app->top() == MainScreen::current() || dynamic_cast<const SearchPage*>(app->top()) != nullptr);
}

float bottomReserve() {
    float room = dockWanted() ? dockHeight() : ui::viewport().safe.bottom;
    if (Watch* watch = Watch::current(); watch != nullptr) {
        room += Watch::kMiniHeight;
    }
    return room;
}

void reserveChanged() {
    if (ui::Application* app = ui::Application::current(); app != nullptr && app->top() != nullptr) {
        app->top()->markDirty();
        app->requestRedraw();
    }
}

void resumeShorts() {
    ui::Application* app = ui::Application::current();
    if (app == nullptr || playerOpen()) {
        return;
    }
    if (auto* page = dynamic_cast<ShortsPage*>(app->top())) {
        page->setActive(true);
    } else if (MainScreen* main = MainScreen::current(); main != nullptr && app->top() == main && main->tab() == MainTab::Shorts) {
        main->shorts()->setActive(true);
    }
}

void syncBars() {
    ui::Application* app = ui::Application::current();
    if (app == nullptr) {
        return;
    }
    const Watch* watch = Watch::current();
    const bool covering = app->floatingFront();
    app->setDockShown(dockWanted() && !(covering && watch != nullptr && watch->steady()));
    const bool full = watch != nullptr && covering && watch->fullscreen();
    const bool dark = full || (covering && watch != nullptr) || ShortsPage::active() != nullptr;
    const bool light = !dark && ui::theme().background.r > 128;
    const int bars = full ? 0 : light ? 2 : 1;
    if (bars != gBars) {
        gBars = bars;
        bridge::send("bars", light ? "light" : "dark", {}, full ? 0 : 1);
    }
}

void applyLook(AppSession& session) {
    dropTextBox();
    paint(lightLook(session));
    ui::Application* app = ui::Application::current();
    if (app == nullptr) {
        return;
    }
    closePlayer();
    gBars = -1;
    app->setDock(nullptr);
    app->replace(makeMain(session));
    syncBars();
}

void prepare(AppSession& session) {
    session.settings().setupDone = true;
    paint(lightLook(session));
    setReserve([] { return bottomReserve(); });
    bridge::send("autopip", {}, {}, session.settings().autoPip ? 1 : 0);
}

void viewportChanged(AppSession& session) {
    (void)session;
    settleDock();
    if (Watch* watch = Watch::current()) {
        watch->geometryChanged();
    }
    syncBars();
}

void foreground(AppSession& session, bool front) {
    gFront = front;
    Watch* watch = Watch::current();
    if (!front) {
        if (ShortsPage* shorts = ShortsPage::active()) {
            shorts->suspend();
        }
        if (watch != nullptr) {
            if (!session.settings().backgroundPlay && watch->playback() != nullptr) {
                watch->playback()->setPaused(true);
            }
            watch->setBackground(true);
        }
        session.saveSettings();
        return;
    }
    gBars = -1;
    if (watch != nullptr) {
        watch->setBackground(false);
    }
    syncBars();
}

int backgroundSleepMs() {
    const Watch* watch = Watch::current();
    return watch != nullptr && watch->sounding() ? 25 : 220;
}

void handleMessages(AppSession& session) {
    ui::Application* app = ui::Application::current();
    if (app == nullptr) {
        return;
    }
    Watch* watch = Watch::current();
    for (const bridge::Message& message : bridge::take()) {
        if (message.name == "insets") {
            ui::Insets next;
            if (std::sscanf(message.text.c_str(), "%f,%f,%f,%f", &next.left, &next.top, &next.right, &next.bottom) == 4) {
                gInsets = next;
                gInsetsChanged = true;
            }
        } else if (message.name == "media") {
            if (message.text == "stop") {
                closePlayer();
            } else if (watch != nullptr) {
                watch->media(message.text, message.number);
            }
        } else if (message.name == "focus") {
            Playback* playback = watch != nullptr ? watch->playback() : nullptr;
            ShortsPage* shorts = ShortsPage::active();
            if (message.text == "loss" || message.text == "pause" || message.text == "noisy") {
                if (shorts != nullptr) {
                    shorts->suspend();
                }
                if (playback != nullptr && playback->playing()) {
                    gHeld = message.text == "pause";
                    playback->setPaused(true);
                }
            } else if (message.text == "gain") {
                if (gHeld && playback != nullptr) {
                    playback->setPaused(false);
                }
                gHeld = false;
            }
        } else if (message.name == "link") {
            gPendingLink = message.text;
        } else if (message.name == "pip") {
            gPip = message.number > 0;
            if (watch != nullptr) {
                watch->setPictureInPicture(gPip);
            }
            syncBars();
        } else if (message.name == "typing") {
            if (SearchPage* search = SearchPage::current()) {
                search->typed(message.text);
            }
        } else if (message.name == "edited") {
            if (SearchPage* search = SearchPage::current()) {
                if (message.number > 0) {
                    search->submitted(message.text);
                } else if (search->searched()) {
                    search->cancelled();
                } else {
                    search->cancelled();
                    app->backPressed();
                }
            }
        } else if (message.name == "written") {
            textAnswered(message.text, message.number > 0);
        } else if (message.name == "voice") {
            if (!message.text.empty()) {
                if (SearchPage* search = SearchPage::current()) {
                    search->submitted(message.text);
                } else {
                    openSearchPage(session, message.text);
                }
            }
        } else if (message.name == "look") {
            if (session.settings().look == "system" && lightLook(session) != gLight) {
                applyLook(session);
            }
        } else if (message.name == "toast") {
            toast(message.text);
        }
        watch = Watch::current();
    }
    if (!gReady && MainScreen::current() != nullptr && app->depth() > 0) {
        gReady = true;
    }
    if (gReady && !gPendingLink.empty()) {
        const std::string link = std::exchange(gPendingLink, std::string());
        openWhenReady(session, link);
    }
    static const ui::Screen* lastTop = nullptr;
    if (app->top() != lastTop) {
        lastTop = app->top();
        syncBars();
    }
    static double checkedAt = 0;
    static std::string shownDownload;
    if (ui::context().timeMs - checkedAt > 1000) {
        checkedAt = ui::context().timeMs;
        std::string name;
        int percent = -1;
        for (const Download& one : session.downloads().list()) {
            if (one.state == DownloadState::Downloading || (one.state == DownloadState::Queued && percent < 0)) {
                name = one.title;
                percent = one.percent();
            }
        }
        const std::string line = name + std::to_string(percent);
        if (line != shownDownload && !(percent < 0 && shownDownload.empty())) {
            shownDownload = line;
            bridge::send("download", name, {}, percent);
        }
    }
    static double last = 0;
    const double now = ui::context().timeMs;
    const double step = std::min(500.0, now - last);
    last = now;
    const int limit = session.settings().breakMinutes;
    if (limit > 0 && gFront && watch != nullptr && watch->sounding()) {
        gWatched += step;
        if (gWatched > limit * 60000.0) {
            gWatched = 0;
            watch->playback()->setPaused(true);
            openMenu("Time for a break?", {{"play_arrow", "Keep watching", [] {
                                                if (Watch* open = Watch::current(); open != nullptr && open->playback() != nullptr) {
                                                    open->playback()->setPaused(false);
                                                }
                                            }},
                                           {"close", "Close the video", [] { closePlayer(); }}});
        }
    }
}

}  // namespace playtube::app::phone
