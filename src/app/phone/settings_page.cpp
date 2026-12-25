#include <algorithm>
#include <functional>
#include <memory>
#include <utility>

#include "app/phone/phone.hpp"
#include "app/phone/playback.hpp"
#include "app/shell/chrome.hpp"
#include "core/log.hpp"
#include "core/utf.hpp"
#include "platform/android/bridge.hpp"
#include "ui/i18n.hpp"

namespace playtube::app::phone {

namespace bridge = platform::bridge;

namespace {

std::string heightName(int height, const std::string& zero) { return height == 0 ? zero : qualityName(height); }

class RowsPage : public Page {
public:
    RowsPage(AppSession& session, const std::string& title) : Page(session, title) {
        auto* scroll = column_->add<ui::VScroll>();
        scroll->width = ui::SizeSpec::fill();
        scroll->height = ui::SizeSpec::fill();
        auto rows = std::make_unique<ui::Box>(ui::Axis::Column);
        rows->width = ui::SizeSpec::fill();
        rows->padding.bottom = 280;
        rows_ = rows.get();
        scroll->setContent(std::move(rows));
    }

protected:
    void heading(const std::string& title) {
        auto* label = rows_->add<ui::Label>(title, text(22, ui::FontWeight::SemiBold));
        label->margin = {26, kSide + 4, 6, kSide + 4};
        label->color = ui::theme().textSecondary;
    }
    MenuRow* row(const std::string& icon, const std::string& title, const std::string& note, std::function<void()> press) {
        return rows_->add<MenuRow>(icon, title, note, std::move(press));
    }
    void onOff(const std::string& icon, const std::string& title, bool& value, std::function<void()> changed = {}) {
        auto* line = rows_->add<MenuRow>(icon, title, "", std::function<void()>{});
        line->setSwitch(value);
        line->onPress = [this, line, &value, changed] {
            value = !value;
            line->setSwitch(value);
            session_.saveSettings();
            if (changed) {
                changed();
            }
        };
    }
    void pick(const std::string& icon, const std::string& title, std::vector<std::string> names, std::function<int()> selected,
              std::function<void(int)> chosen) {
        const int now = selected();
        auto* line = rows_->add<MenuRow>(icon, title, now >= 0 ? names[static_cast<std::size_t>(now)] : "", std::function<void()>{});
        line->onPress = [this, line, title, names, selected, chosen] {
            openChoice(title, names, selected(), [this, line, names, chosen](int index) {
                chosen(index);
                session_.saveSettings();
                line->setNote(names[static_cast<std::size_t>(index)]);
            });
        };
    }
    void height(const std::string& icon, const std::string& title, int& value, const std::string& zero) {
        std::vector<int> heights = {2160, 1440, 1080, 720, 480, 360, 240, 144};
        if (!zero.empty()) {
            heights.insert(heights.begin(), 0);
        }
        std::vector<std::string> names;
        for (const int one : heights) {
            names.push_back(heightName(one, zero));
        }
        pick(icon, title, names,
             [heights, &value] {
                 const auto found = std::find(heights.begin(), heights.end(), value);
                 return found == heights.end() ? -1 : static_cast<int>(found - heights.begin());
             },
             [heights, &value](int index) { value = heights[static_cast<std::size_t>(index)]; });
    }
    ui::Box* rows_;
};

class SponsorPage : public RowsPage {
public:
    explicit SponsorPage(AppSession& session) : RowsPage(session, "SponsorBlock") {
        onOff("fast_forward", "Skip segments", session_.settings().sponsorBlock);
        heading("Skip these");
        for (const std::string& id : sponsorCategoryIds()) {
            auto* line = row("", ui::tr("settings.sponsor." + id), "", {});
            const auto on = [this, id] {
                const auto& chosen = session_.settings().sponsorCategories;
                return std::find(chosen.begin(), chosen.end(), id) != chosen.end();
            };
            line->setSwitch(on());
            line->onPress = [this, id, on, line] {
                auto& chosen = session_.settings().sponsorCategories;
                if (on()) {
                    chosen.erase(std::remove(chosen.begin(), chosen.end(), id), chosen.end());
                } else {
                    chosen.push_back(id);
                }
                session_.saveSettings();
                line->setSwitch(on());
            };
        }
    }
};

class TopicsPage : public RowsPage {
public:
    explicit TopicsPage(AppSession& session) : RowsPage(session, "Home topics") {
        addBarIcon("add", [this] {
            askText("New topic", {}, "Topic", [this](const std::string& words) {
                if (!words.empty()) {
                    own();
                    if (!addTopic(session_.settings(), words)) {
                        toast("That topic is already there, or the list is full");
                    }
                    saved();
                }
            });
        });
        addBarIcon("replay", [this] {
            openConfirm("Go back to the default topics?", {}, "Reset", [this] {
                session_.settings().customTopics = false;
                session_.settings().homeRows.clear();
                saved();
            });
        });
        build();
    }

private:
    void own() {
        Settings& settings = session_.settings();
        if (!settings.customTopics) {
            settings.homeRows = homeRows(session_);
            settings.customTopics = true;
        }
    }
    void saved() {
        session_.saveSettings();
        reloadMain(session_);
        build();
    }
    void build() {
        rows_->clearChildren();
        for (const std::string& topic : homeTopics(session_)) {
            auto* line = rows_->add<ui::Box>(ui::Axis::Row);
            line->width = ui::SizeSpec::fill();
            line->crossAlign = ui::CrossAlign::Center;
            line->padding = {6, 12, 6, kSide + 4};
            auto* label = line->add<ui::Label>(topic, text(26));
            label->width = ui::SizeSpec::fill();
            line->add<IconTap>("keyboard_arrow_up", [this, topic] {
                own();
                auto& all = session_.settings().homeRows;
                std::ptrdiff_t last = -1;
                for (std::size_t i = 0; i < all.size(); ++i) {
                    if (all[i].kind != HomeRowKind::Topic) {
                        continue;
                    }
                    if (all[i].topic == topic) {
                        if (last >= 0) {
                            std::swap(all[i], all[static_cast<std::size_t>(last)]);
                        }
                        break;
                    }
                    last = static_cast<std::ptrdiff_t>(i);
                }
                saved();
            }, 40.0f, 72.0f);
            line->add<IconTap>("close", [this, topic] {
                own();
                auto& all = session_.settings().homeRows;
                all.erase(std::remove_if(all.begin(), all.end(), [&](const HomeRow& r) { return r.kind == HomeRowKind::Topic && r.topic == topic; }), all.end());
                saved();
            }, 38.0f, 72.0f);
        }
        markDirty();
    }
};

class SettingsPage : public RowsPage {
public:
    explicit SettingsPage(AppSession& session) : RowsPage(session, "Settings") {
        Settings& settings = session_.settings();
        heading("General");
        pick("dark_mode", "Appearance", {"Dark", "Light", "Same as phone"},
             [&settings] { return settings.look == "light" ? 1 : settings.look == "system" ? 2 : 0; },
             [this, &settings](int index) {
                 settings.look = index == 1 ? "light" : index == 2 ? "system" : "dark";
                 AppSession* shared = &session_;
                 later([shared] { applyLook(*shared); });
             });
        row("dashboard", "Home topics", "", [this] { push<TopicsPage>(); });
        onOff("shorts", "Show Shorts", settings.shorts, [this] { reloadMain(session_); });
        pick("timer", "Remind me to take a break", {"Off", "Every 15 minutes", "Every 30 minutes", "Every hour", "Every 2 hours"},
             [&settings] {
                 const int all[] = {0, 15, 30, 60, 120};
                 const auto* found = std::find(std::begin(all), std::end(all), settings.breakMinutes);
                 return found == std::end(all) ? -1 : static_cast<int>(found - std::begin(all));
             },
             [&settings](int index) {
                 const int all[] = {0, 15, 30, 60, 120};
                 settings.breakMinutes = all[index];
             });
        languageRow();

        heading("Playback");
        height("high_quality", "Quality on Wi-Fi", settings.maxHeight, "");
        height("data_usage", "Quality on mobile data", settings.mobileHeight, "Same as Wi-Fi");
        onOff("autorenew", "Autoplay next video", settings.autoplay);
        onOff("headphones", "Keep playing in the background", settings.backgroundPlay);
        onOff("picture_in_picture_alt", "Pop out when leaving the app", settings.autoPip, [&settings] { bridge::send("autopip", {}, {}, settings.autoPip ? 1 : 0); });
        pick("subtitles", "Caption size", {"Small", "Normal", "Large", "Very large"},
             [&settings] { return settings.subtitleSize == "small" ? 0 : settings.subtitleSize == "large" ? 2 : settings.subtitleSize == "larger" ? 3 : 1; },
             [&settings](int index) {
                 const char* const names[] = {"small", "normal", "large", "larger"};
                 settings.subtitleSize = names[index];
             });
        onOff("closed_caption", "Dark box behind captions", settings.subtitleBackground);

        heading("Downloads");
        height("file_download", "Download quality", settings.downloadHeight, "Same as playback");
        onOff("lock", "Download on Wi-Fi only", settings.wifiDownloads);
        row("video_library", "Downloads", "", [this] { openDownloadsPage(session_); });

        heading("Extras");
        row("fast_forward", "SponsorBlock", settings.sponsorBlock ? "On" : "Off", [this] { push<SponsorPage>(); });
        onOff("thumb_down_off_alt", "Show dislikes", settings.dislikes);
        onOff("article", "DeArrow titles and thumbnails", settings.dearrow, [this] { reloadMain(session_); });
        auto* invidious = row("public", "Invidious fallback", settings.invidious.empty() ? "Off" : settings.invidious, {});
        invidious->onPress = [this, invidious] {
            askText("Invidious address", session_.settings().invidious, "https://", [this, invidious](const std::string& words) {
                session_.settings().invidious = cleanInvidious(words);
                session_.saveSettings();
                invidious->setNote(session_.settings().invidious.empty() ? "Off" : session_.settings().invidious);
            });
        };

        heading("History and privacy");
        onOff("history", "Keep watch history on this phone", settings.localHistory);
        onOff("cloud_upload", "Send watch history to my account", settings.watchHistory);
        row("delete", "Clear history on this phone", "", [this] {
            openConfirm("Clear watch history on this phone?", {}, "Clear", [this] {
                session_.library().clearWatched();
                session_.library().save();
                toast("History cleared");
            });
        });
        row("search", "Clear search history", "", [this] {
            openConfirm("Clear search history?", {}, "Clear", [this] {
                session_.settings().recentSearches.clear();
                session_.saveSettings();
                toast("Search history cleared");
            });
        });

        heading("Account");
        if (session_.account().signedIn()) {
            row("exit_to_app", "Sign out", session_.account().name(), [this] {
                openConfirm("Sign out?", {}, "Sign out", [this] { signOut(session_); });
            });
        } else {
            row("person", "Sign in", "", [this] { openSignInPage(session_); });
        }

        heading("About");
        row("info", "Version", bridge::ask("version"), {});
        row("description", "Licenses", "", [this] {
            if (ui::Application* app = ui::Application::current()) {
                app->push(makeLicenses(session_));
            }
        });
    }

private:
    template <typename T>
    void push() {
        if (ui::Application* app = ui::Application::current()) {
            app->push(std::make_unique<T>(session_));
        }
    }

    void languageRow() {
        const auto& languages = uiLanguages();
        std::vector<std::string> names{"Same as phone"};
        for (const auto& language : languages) {
            names.push_back(language.second);
        }
        pick("language", "Language of video titles and categories", names,
             [this, &languages] {
                 for (std::size_t i = 0; i < languages.size(); ++i) {
                     if (languages[i].first == session_.settings().language) {
                         return static_cast<int>(i) + 1;
                     }
                 }
                 return 0;
             },
             [this, &languages](int index) {
                 session_.settings().language = index == 0 ? std::string() : languages[static_cast<std::size_t>(index - 1)].first;
                 AppSession* shared = &session_;
                 later([shared] {
                     if (shared->applyLanguage) {
                         shared->applyLanguage(shared->settings().language);
                     }
                     shared->dropKept();
                     reloadMain(*shared);
                 });
             });
    }
};

}  // namespace

void openSettingsPage(AppSession& session) {
    if (ui::Application* app = ui::Application::current()) {
        app->push(std::make_unique<SettingsPage>(session));
    }
}

bool addTopicTo(AppSession& session, const std::string& topic) {
    Settings& settings = session.settings();
    if (!settings.customTopics) {
        settings.homeRows = homeRows(session);
        settings.customTopics = true;
    }
    const bool added = addTopic(settings, topic);
    session.saveSettings();
    if (added) {
        reloadMain(session);
    }
    return added;
}

}  // namespace playtube::app::phone
