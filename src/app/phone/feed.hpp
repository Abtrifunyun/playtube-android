#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/phone/cards.hpp"
#include "app/phone/kit.hpp"
#include "app/shell/screen.hpp"
#include "core/result.hpp"
#include "youtube/models.hpp"

namespace playtube::app::phone {

class Feed : public FlexList, private FlexList::Source {
public:
    using Result = core::Result<youtube::VideoPage>;
    using First = std::function<Result(const core::CancelToken& cancel)>;
    using More = std::function<Result(const std::string& token, const core::CancelToken& cancel)>;
    enum class Look { Cards, Rows };

    Feed(ShellScreen& owner, Look look);

    ui::View* addHeader(std::unique_ptr<ui::View> header);
    void load(First first, More more, bool keepOld = false);
    void show(youtube::VideoPage page, More more = {});
    void clear();
    void filter(std::function<bool(const youtube::Video&)> keep);
    void remove(const std::string& videoId);
    void message(const std::string& words);
    const std::vector<youtube::Video>& videos() const { return videos_; }
    bool loading() const { return loading_; }

    bool shelf = true;
    bool shorts = true;
    bool canRefresh = true;
    bool numbers = false;
    std::string emptyText = "Nothing here yet.";
    std::string playingId;
    std::function<void(const youtube::Video& video, std::size_t index)> onOpen;
    std::function<void(std::vector<MenuItem>& items, const youtube::Video& video)> menuExtras;
    std::function<void(const youtube::VideoPage& page)> onPage;
    std::function<std::string(const youtube::Video& video)> note;

private:
    enum Kind { kCard, kRow, kChannel, kShelf, kState, kHeaderBase = 100 };
    struct Item {
        int kind = kCard;
        std::size_t index = 0;
        std::vector<youtube::Video> shorts;
    };
    class Shelf;
    class State;

    int count() override;
    int kind(int index) override;
    bool wide(int index) override;
    float height(int index, float width, ui::TextMetrics& metrics) override;
    std::unique_ptr<ui::View> create(int kind) override;
    void bind(ui::View& view, int index) override;

    void append(const youtube::VideoPage& page);
    void rebuild();
    void fetchMore();
    void fetchFirst(bool keepOld);
    void open(const youtube::Video& video, std::size_t index);
    void menu(const youtube::Video& video);

    ShellScreen& owner_;
    Look look_;
    struct Header {
        ui::View* view = nullptr;
        std::unique_ptr<ui::View> parked;
    };
    std::vector<Header> headers_;
    std::vector<Item> items_;
    std::vector<youtube::Video> videos_;
    std::vector<std::size_t> pageStarts_;
    std::function<bool(const youtube::Video&)> keep_;
    First first_;
    More more_;
    std::string token_;
    std::string error_;
    std::string text_;
    bool loading_ = false;
    bool loadingMore_ = false;
    bool loadedOnce_ = false;
    unsigned generation_ = 0;
};

}  // namespace playtube::app::phone
