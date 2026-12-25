#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/phone/kit.hpp"
#include "app/shell/screen.hpp"
#include "app/shell/screens.hpp"
#include "app/shell/session.hpp"
#include "core/task.hpp"
#include "youtube/models.hpp"
#include "youtube/search_filters.hpp"

namespace playtube::app::phone {

std::unique_ptr<ui::Screen> makeMain(AppSession& session);
void handleMessages(AppSession& session);
void viewportChanged(AppSession& session);
void foreground(AppSession& session, bool front);
void prepare(AppSession& session);
int backgroundSleepMs();
ui::Insets windowInsets();
bool insetsChanged();

class Feed;

enum class MainTab { Home, Shorts, Subscriptions, You };
void openMainTab(MainTab tab);
MainTab currentMainTab();
void reloadMain(AppSession& session);
float bottomReserve();
void reserveChanged();
void syncBars();
bool dockWanted();
float dockHeight();
void settleDock();
void stopShorts();
void shuffle(std::vector<youtube::Video>& videos);
void popToMain();
void resumeShorts();
void leaveShorts();
void chooseBell(AppSession& session, const std::string& channelId);

void play(AppSession& session, const youtube::Video& video, Queue queue = nullptr, std::size_t index = 0);
void playId(AppSession& session, const std::string& videoId, double at = -1);
bool playerOpen();
void closePlayer();
void minimizePlayer();
void openShortsAt(AppSession& session, Queue queue, std::size_t index);
std::unique_ptr<ShellScreen> makeShortsPage(AppSession& session, Queue queue, std::size_t index, bool tab);

void openLink(AppSession& session, const std::string& link);
void openChannelPage(AppSession& session, const std::string& channelId, const std::string& name = {});
void openPlaylistPage(AppSession& session, const youtube::Video& playlist);
void openSearchPage(AppSession& session, const std::string& query = {});
void openSettingsPage(AppSession& session);
void openHistoryPage(AppSession& session);
void openFeedPage(AppSession& session, const std::string& title, const std::string& browseId);
void openPlaylistsPage(AppSession& session);
void openDownloadsPage(AppSession& session);
void openExplorePage(AppSession& session, const std::string& title, const std::string& query);
void openNotificationsPage(AppSession& session);
void openSignInPage(AppSession& session);
void signOut(AppSession& session);

void share(const std::string& text, const std::string& title);
void shareVideo(const youtube::Video& video, double at = -1);
void openInBrowser(const std::string& url);
void copyText(const std::string& text);
void videoMenu(AppSession& session, const youtube::Video& video, std::vector<MenuItem> first = {},
               std::vector<MenuItem> last = {});
void saveToPlaylist(AppSession& session, const std::string& videoId);
void downloadVideo(AppSession& session, const youtube::Video& video);
bool signedInOrAsk(AppSession& session, const std::string& purpose);
void showPlaylistChoices(AppSession& session, const std::string& videoId, std::vector<youtube::PlaylistChoice> choices);
void feedbackItems(AppSession& session, const youtube::Video& video, std::vector<MenuItem>& items);
void playlistItems(AppSession& session, const youtube::Video& list, const youtube::Video& video,
                   std::vector<MenuItem>& items, std::function<void()> removed);
void playlistMenu(AppSession& session, const youtube::Video& list, std::vector<MenuItem>& items,
                  std::function<void(const std::string&)> renamed);
void historyItems(AppSession& session, const youtube::Video& video, std::vector<MenuItem>& items,
                  std::function<void()> removed);
void historyMenu(AppSession& session, std::vector<MenuItem>& items, std::function<void()> changed);
void removeFromPlaylist(AppSession& session, const std::string& playlistId, const std::string& videoId,
                        const std::string& setVideoId, const std::string& title, std::function<void()> removed);
void newPlaylistItem(AppSession& session, const std::string& videoId, std::vector<MenuItem>& items);
void loadNotifications(AppSession& session, ShellScreen& page, Feed& feed);
bool addTopicTo(AppSession& session, const std::string& topic);
void openPostComments(AppSession& session, const std::string& params);
void textAnswered(const std::string& text, bool accepted);
void dropTextBox();
void applyLook(AppSession& session);
void askText(const std::string& title, const std::string& initial, const std::string& hint,
             std::function<void(const std::string&)> done, bool multiline = false);

const core::CancelToken& forever();

template <typename T>
void background(std::function<T()> job, std::function<void(T)> done) {
    if (ui::Application* app = ui::Application::current()) {
        core::runAsync<T>(app->pool(), app->mainQueue(), std::move(job), std::move(done), forever());
    }
}

template <typename T>
void account(AppSession& session, std::function<core::Result<T>(const std::string& token)> call,
             std::function<void(core::Result<T>)> done) {
    AppSession* shared = &session;
    background<core::Result<T>>([shared, call = std::move(call)] { return shared->signedIn<T>(call); },
                                std::move(done));
}

class Jobs {
public:
    virtual ~Jobs() { token_.cancel(); }

protected:
    template <typename T>
    void run(std::function<T()> job, std::function<void(T)> done) {
        if (ui::Application* app = ui::Application::current()) {
            core::runAsync<T>(app->pool(), app->mainQueue(), std::move(job), std::move(done), token_);
        }
    }
    core::CancelToken token_;
};

class Page : public ShellScreen {
public:
    Page(AppSession& session, const std::string& title, bool backButton = true);
    ui::Box* bar() const { return bar_; }
    ui::Box* column() const { return column_; }
    void setTitle(const std::string& title);
    void addBarIcon(const std::string& icon, std::function<void()> press);
    void setBarShown(bool shown);

protected:
    void layout(ui::TextMetrics& metrics) override;
    ui::Box* column_ = nullptr;
    ui::Box* bar_ = nullptr;
    ui::Label* title_ = nullptr;
};

}  // namespace playtube::app::phone
