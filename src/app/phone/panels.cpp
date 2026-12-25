#include "app/phone/panels.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <memory>
#include <set>
#include <utility>

#include "app/phone/sections.hpp"
#include "app/shell/chrome.hpp"
#include "core/log.hpp"
#include "core/utf.hpp"
#include "platform/platform.hpp"
#include "ui/widgets.hpp"
#include "youtube/parse.hpp"
#include "youtube/playback.hpp"

namespace playtube::app::phone {

namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }

double timestampAt(const std::string& text, std::size_t at, std::size_t& end) {
    std::size_t i = at;
    double total = 0;
    int parts = 0;
    while (i < text.size() && digit(text[i])) {
        std::size_t from = i;
        int value = 0;
        while (i < text.size() && digit(text[i]) && i - from < 3) {
            value = value * 10 + (text[i] - '0');
            ++i;
        }
        if (parts > 0 && i - from != 2) {
            return -1;
        }
        total = total * 60 + value;
        ++parts;
        if (parts < 3 && i + 1 < text.size() && text[i] == ':' && digit(text[i + 1])) {
            ++i;
            continue;
        }
        break;
    }
    end = i;
    const bool closed = i >= text.size() || (!digit(text[i]) && text[i] != ':');
    return parts >= 2 && closed ? total : -1;
}

class CommentRow : public ui::Box {
public:
    CommentRow() : ui::Box(ui::Axis::Row) {
        crossAlign = ui::CrossAlign::Start;
        width = ui::SizeSpec::fill();
        padding = {14, kSide, 14, kSide};
        gap = 16;
        avatar_ = add<Avatar>(52.0f);
        avatar_->onPress = [this] {
            if (onChannel) {
                const auto run = onChannel;
                run();
            }
        };
        auto* column = add<ui::Box>(ui::Axis::Column);
        column->width = ui::SizeSpec::fill();
        column->gap = 7;
        pinned_ = column->add<ui::Label>("", text(19));
        pinned_->color = ui::theme().textSecondary;
        author_ = column->add<ui::Label>("", text(20, ui::FontWeight::SemiBold));
        author_->width = ui::SizeSpec::fill();
        author_->color = ui::theme().textSecondary;
        auto* body = column->add<Tap>([this] {
            if (onExpand) {
                const auto run = onExpand;
                run();
            }
        }, ui::Axis::Column);
        body->width = ui::SizeSpec::fill();
        body->crossAlign = ui::CrossAlign::Start;
        body->onHold = [this] {
            if (onMenu) {
                const auto run = onMenu;
                run();
            }
        };
        label_ = body->add<ui::Label>("", text(24));
        label_->width = ui::SizeSpec::fill();
        times_ = column->add<ui::Box>(ui::Axis::Row);
        times_->gap = 10;
        for (int i = 0; i < 4; ++i) {
            chips_[i] = times_->add<Chip>("0:00", [this, i] {
                if (onTime && i < static_cast<int>(seconds_.size())) {
                    onTime(seconds_[static_cast<std::size_t>(i)]);
                }
            });
            chips_[i]->height = ui::SizeSpec::fixed(50);
        }
        auto* actions = column->add<ui::Box>(ui::Axis::Row);
        actions->crossAlign = ui::CrossAlign::Center;
        actions->gap = 6;
        actions->margin.left = -14;
        like_ = actions->add<IconTap>("thumb_up_off_alt", [this] {
            if (onLike) {
                const auto run = onLike;
                run();
            }
        }, 30.0f, 58.0f);
        likes_ = actions->add<ui::Label>("", text(20));
        likes_->color = ui::theme().textSecondary;
        likes_->margin.right = 14;
        heart_ = actions->add<IconPicture>("favorite", 26.0f, ui::Color{0xFF, 0x20, 0x40, 0xFF});
        reply_ = actions->add<IconTap>("chat_bubble_outline", [this] {
            if (onReply) {
                const auto run = onReply;
                run();
            }
        }, 30.0f, 58.0f);
        replies_ = actions->add<Tap>([this] {
            if (onReplies) {
                const auto run = onReplies;
                run();
            }
        });
        replies_->padding = {12, 14, 12, 10};
        repliesText_ = replies_->add<ui::Label>("", text(22, ui::FontWeight::SemiBold));
        repliesText_->color = ui::Color{0x3E, 0xA6, 0xFF, 0xFF};
    }

    void show(const youtube::Comment& comment, bool whole, bool nested) {
        padding.left = nested ? kSide + 60 : kSide;
        avatar_->show(comment.author, comment.avatar);
        std::string line = comment.author;
        if (!comment.publishedText.empty()) {
            line += " \xC2\xB7 " + comment.publishedText;
        }
        if (comment.authorVerified) {
            line += " \xE2\x9C\x93";
        }
        author_->setText(line);
        author_->color = comment.authorIsOwner ? ui::theme().text : ui::theme().textSecondary;
        pinned_->setText(comment.pinnedText.empty() ? "Pinned" : comment.pinnedText);
        pinned_->visible = comment.pinned;
        heart_->visible = comment.hearted;
        like_->color = comment.rating == youtube::Rating::Like ? ui::Color{0x3E, 0xA6, 0xFF, 0xFF} : ui::theme().text;
        like_->setIcon(comment.rating == youtube::Rating::Like ? "thumb_up" : "thumb_up_off_alt");
        label_->maxLines = whole ? 0 : 5;
        label_->setText(core::withoutEmoji(comment.text));
        likes_->setText(comment.likesText);
        repliesText_->setText(comment.repliesText.empty() ? "Replies" : comment.repliesText + " replies");
        replies_->visible = !comment.repliesContinuation.empty() && !nested;
        seconds_.clear();
        for (const TextLink& link : linksIn(comment.text, 12)) {
            if (link.seconds >= 0 && seconds_.size() < 4) {
                chips_[seconds_.size()]->setLabel(link.text);
                seconds_.push_back(link.seconds);
            }
        }
        for (std::size_t i = 0; i < 4; ++i) {
            chips_[i]->visible = i < seconds_.size();
        }
        times_->visible = !seconds_.empty();
        markDirty();
    }

    std::function<void()> onChannel;
    std::function<void()> onExpand;
    std::function<void()> onLike;
    std::function<void()> onReply;
    std::function<void()> onReplies;
    std::function<void()> onMenu;
    std::function<void(double)> onTime;
    IconTap* likeIcon() const { return like_; }

private:
    Avatar* avatar_;
    ui::Label* pinned_;
    IconPicture* heart_;
    ui::Label* author_;
    ui::Label* label_;
    ui::Box* times_;
    Chip* chips_[4];
    IconTap* like_;
    ui::Label* likes_;
    IconTap* reply_;
    Tap* replies_;
    ui::Label* repliesText_;
    std::vector<double> seconds_;
};

class MoreRow : public Tap {
public:
    MoreRow() {
        width = ui::SizeSpec::fill();
        padding = {18, kSide, 18, kSide};
        gap = 14;
        spinner_ = add<ui::Spinner>();
        label_ = add<ui::Label>("", text(23));
        label_->width = ui::SizeSpec::fill();
        label_->maxLines = 3;
        label_->color = ui::theme().textSecondary;
    }
    void show(bool busy, const std::string& text) {
        spinner_->visible = busy;
        label_->setText(text);
        markDirty();
    }

private:
    ui::Spinner* spinner_;
    ui::Label* label_;
};

class CommentsPanel : public FlexList, private FlexList::Source, private Jobs {
public:
    CommentsPanel(AppSession& session, CommentSource source, SeekTo seek)
        : session_(session), source_(std::move(source)), next_(source_.first), seek_(std::move(seek)) {
        cardWidth = 100000;
        setSource(this);
        onNearEnd = [this] { fetch(); };
        if (!source_.newest.empty()) {
            sorts_ = std::make_unique<HScroll>();
            sorts_->margin.bottom = 8;
            sorts_->row()->add<Chip>("Comment", [this] { write(); }, "edit");
            sorts_->row()->add<Chip>("Top", [this] { sort(0); })->setSelected(true);
            sorts_->row()->add<Chip>("Newest", [this] { sort(1); });
        }
        reload();
        fetch();
    }
    ~CommentsPanel() override { life_.cancel(); }

private:
    struct Entry {
        youtube::Comment comment;
        bool whole = false;
        bool nested = false;
        bool open = false;
        bool fetching = false;
        std::string replies;
    };
    enum { kComment, kMore, kSorts };

    void sort(int which) {
        const auto& chips = sortRow_->row()->children();
        for (std::size_t i = 1; i < chips.size(); ++i) {
            static_cast<Chip*>(chips[i].get())->setSelected(static_cast<int>(i) - 1 == which);
        }
        token_.cancel();
        token_ = core::CancelToken();
        busy_ = false;
        note_.clear();
        entries_.clear();
        next_ = which == 1 ? source_.newest : source_.top.empty() ? source_.first : source_.top;
        reload(true);
        fetch();
    }

    int lead() const { return source_.newest.empty() ? 0 : 1; }
    int count() override {
        return lead() + static_cast<int>(entries_.size()) + (busy_ || !next_.empty() || !note_.empty() ? 1 : 0);
    }
    int kind(int index) override {
        if (index < lead()) {
            return kSorts;
        }
        return index - lead() < static_cast<int>(entries_.size()) ? kComment : kMore;
    }
    bool wide(int index) override {
        (void)index;
        return true;
    }
    float height(int index, float width, ui::TextMetrics& metrics) override {
        if (kind(index) != kComment) {
            return kind(index) == kMore ? 90 : 74;
        }
        const Entry& entry = entries_[static_cast<std::size_t>(index - lead())];
        if (!probe_) {
            probe_ = std::make_unique<CommentRow>();
        }
        probe_->show(entry.comment, entry.whole, entry.nested);
        return ui::resolveSize(*probe_, {width, 1.0e6f}, metrics).height;
    }
    std::unique_ptr<ui::View> create(int kind) override {
        if (kind == kMore) {
            return std::make_unique<MoreRow>();
        }
        if (kind == kSorts) {
            sortRow_ = sorts_.get();
            return std::move(sorts_);
        }
        return std::make_unique<CommentRow>();
    }
    void bind(ui::View& view, int index) override {
        if (kind(index) == kSorts) {
            return;
        }
        if (kind(index) == kMore) {
            auto& row = static_cast<MoreRow&>(view);
            row.show(note_.empty(), note_);
            row.onPress = [this] {
                if (!note_.empty() && !busy_) {
                    note_.clear();
                    fetch();
                }
            };
            return;
        }
        auto& row = static_cast<CommentRow&>(view);
        const Entry& entry = entries_[static_cast<std::size_t>(index - lead())];
        row.show(entry.comment, entry.whole, entry.nested);
        const std::string id = entry.comment.id;
        row.onExpand = [this, id] {
            if (Entry* found = find(id)) {
                found->whole = !found->whole;
                reload();
            }
        };
        row.onTime = [this](double seconds) {
            if (seek_) {
                seek_(seconds);
            }
        };
        row.onReplies = [this, id] { toggleReplies(id); };
        row.onLike = [this, id] { like(id); };
        row.onReply = [this, id] { reply(id); };
        row.onMenu = [this, id] { menu(id); };
        row.onChannel = [this, author = entry.comment.author, channel = entry.comment.authorChannelId] {
            AppSession* session = &session_;
            closeSheet();
            minimizePlayer();
            if (channel.empty()) {
                openSearchPage(*session, author);
            } else {
                openChannelPage(*session, channel, author);
            }
        };
    }

    void like(const std::string& id) {
        Entry* entry = find(id);
        if (entry == nullptr || source_.post || !signedInOrAsk(session_, "Sign in to like comments")) {
            return;
        }
        const youtube::Rating before = entry->comment.rating;
        const youtube::Rating wanted = before == youtube::Rating::Like ? youtube::Rating::None : youtube::Rating::Like;
        if (wanted == youtube::Rating::None && entry->comment.unlikeAction.empty()) {
            toast("YouTube does not let this app take that like back");
            return;
        }
        const youtube::Comment comment = entry->comment;
        entry->comment.rating = wanted;
        reload();
        send([this_ = &session_, video = source_.videoId, comment, wanted](const std::string& token) { return this_->youtube().rateComment(video, comment, wanted, token); },
             "", [this, id, before](bool good) {
                 if (Entry* now = find(id); now != nullptr && !good) {
                     now->comment.rating = before;
                     reload();
                 }
             });
    }

    void reply(const std::string& id) {
        const Entry* entry = find(id);
        if (entry == nullptr || source_.post || !signedInOrAsk(session_, "Sign in to reply")) {
            return;
        }
        askText("Reply to " + entry->comment.author, {}, "Add a reply", guard([this, comment = entry->comment](const std::string& words) {
            if (!words.empty()) {
                send([shared = &session_, video = source_.videoId, comment, words](const std::string& token) { return shared->youtube().replyToComment(video, comment, words, token); },
                     "Reply sent", {});
            }
        }), true);
    }

    void write() {
        if (!signedInOrAsk(session_, "Sign in to comment")) {
            return;
        }
        askText("Comment", {}, "Add a comment", guard([this](const std::string& words) {
            if (!words.empty()) {
                send([shared = &session_, video = source_.videoId, params = createParams_, words](const std::string& token) { return shared->youtube().postComment(video, words, token, params); },
                     "Comment sent", {});
            }
        }), true);
    }

    void menu(const std::string& id) {
        const Entry* entry = find(id);
        if (entry == nullptr) {
            return;
        }
        std::vector<MenuItem> items;
        items.push_back({"content_copy", "Copy", [words = entry->comment.text] { copyText(words); }});
        if (!entry->comment.deleteAction.empty()) {
            items.push_back({"delete", "Delete my comment", guard0([this, comment = entry->comment] {
                                 send([shared = &session_, comment](const std::string& token) { return shared->youtube().deleteComment(comment, token); }, "Comment deleted",
                                      [this, gone = comment.id](bool good) {
                                          if (good) {
                                              entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.comment.id == gone; }), entries_.end());
                                              reload();
                                          }
                                      });
                             })});
        }
        openMenu("", std::move(items));
    }

    std::function<void(const std::string&)> guard(std::function<void(const std::string&)> run) const {
        return [token = life_, run = std::move(run)](const std::string& words) {
            if (!token.cancelled()) {
                run(words);
            }
        };
    }
    std::function<void()> guard0(std::function<void()> run) const {
        return [token = life_, run = std::move(run)] {
            if (!token.cancelled()) {
                run();
            }
        };
    }

    void send(std::function<core::Result<core::Unit>(const std::string&)> call, const std::string& said, std::function<void(bool)> after) {
        AppSession* session = &session_;
        const core::CancelToken life = life_;
        phone::background<core::Result<core::Unit>>([session, call = std::move(call)] { return session->signedIn<core::Unit>(call); },
                                             [life, said, after = std::move(after)](core::Result<core::Unit> done) {
                                                 if (!done.ok()) {
                                                     PF_LOG_WARN("comment action: %s", done.error().message.c_str());
                                                     toast(errorText(done.error()));
                                                 } else if (!said.empty()) {
                                                     toast(said);
                                                 }
                                                 if (after && !life.cancelled()) {
                                                     after(done.ok());
                                                 }
                                             });
    }

    Entry* find(const std::string& id) {
        for (Entry& entry : entries_) {
            if (entry.comment.id == id) {
                return &entry;
            }
        }
        return nullptr;
    }

    void fetch() {
        if (busy_ || next_.empty() || !note_.empty()) {
            return;
        }
        busy_ = true;
        AppSession* session = &session_;
        const std::string token = next_;
        const core::CancelToken cancel = token_;
        run<core::Result<youtube::CommentPage>>(
            [session, token, cancel, post = source_.post] {
                if (post) {
                    return session->youtube().postComments(token, cancel);
                }
                auto page = session->youtube().comments(token, cancel);
                if (page.ok() && session->account().signedIn()) {
                    auto mine = session->signedIn<youtube::CommentPage>(
                        [&](const std::string& access) { return session->youtube().commentsSignedIn(token, access, cancel); }, cancel);
                    if (mine.ok()) {
                        youtube::adoptCommentActions(page.value().items, mine.value().items);
                    }
                }
                return page;
            },
            [this](core::Result<youtube::CommentPage> page) {
                busy_ = false;
                if (!page.ok()) {
                    note_ = errorText(page.error()) + " Tap to try again.";
                    reload();
                    return;
                }
                next_ = page.value().continuation;
                if (!page.value().createParams.empty()) {
                    createParams_ = page.value().createParams;
                }
                for (youtube::Comment& comment : page.value().items) {
                    if (find(comment.id) == nullptr) {
                        entries_.push_back({std::move(comment), false, false, false, false, {}});
                    }
                }
                if (entries_.empty()) {
                    note_ = "No comments yet.";
                }
                reload();
            });
    }

    void toggleReplies(const std::string& id) {
        Entry* parent = find(id);
        if (parent == nullptr || parent->fetching) {
            return;
        }
        const auto at = static_cast<std::size_t>(parent - entries_.data());
        if (parent->open) {
            parent->open = false;
            std::size_t end = at + 1;
            while (end < entries_.size() && entries_[end].nested) {
                ++end;
            }
            entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(at) + 1, entries_.begin() + static_cast<std::ptrdiff_t>(end));
            reload();
            return;
        }
        parent->fetching = true;
        AppSession* session = &session_;
        const std::string token = parent->comment.repliesContinuation;
        const core::CancelToken cancel = token_;
        run<std::vector<youtube::Comment>>(
            [session, token, cancel, post = source_.post] {
                std::vector<youtube::Comment> all;
                std::string next = token;
                for (int i = 0; i < 5 && !next.empty(); ++i) {
                    auto page = post ? session->youtube().postComments(next, cancel) : session->youtube().comments(next, cancel);
                    if (!page.ok()) {
                        break;
                    }
                    all.insert(all.end(), page.value().items.begin(), page.value().items.end());
                    next = page.value().continuation;
                }
                return all;
            },
            [this, id](std::vector<youtube::Comment> replies) {
                Entry* now = find(id);
                if (now == nullptr) {
                    return;
                }
                now->fetching = false;
                now->open = true;
                const auto place = now - entries_.data();
                std::vector<Entry> added;
                for (youtube::Comment& reply : replies) {
                    if (find(reply.id) == nullptr) {
                        added.push_back({std::move(reply), false, true, false, false, {}});
                    }
                }
                entries_.insert(entries_.begin() + place + 1, added.begin(), added.end());
                reload();
            });
    }

    AppSession& session_;
    CommentSource source_;
    std::string next_;
    SeekTo seek_;
    std::unique_ptr<HScroll> sorts_;
    HScroll* sortRow_ = nullptr;
    core::CancelToken life_;
    std::string createParams_;
    std::vector<Entry> entries_;
    std::string note_;
    bool busy_ = false;
    std::unique_ptr<CommentRow> probe_;
};

class ChatList : public FlexList, private FlexList::Source, private Jobs {
public:
    ChatList(AppSession& session, std::string first, std::string videoId, std::string channelId)
        : session_(session), next_(std::move(first)), videoId_(std::move(videoId)), channelId_(std::move(channelId)) {
        cardWidth = 100000;
        setSource(this);
        fetch();
    }
    ~ChatList() override {
        if (ui::Application* app = ui::Application::current()) {
            app->cancelTimers(this);
        }
    }

    void write() {
        if (!signedInOrAsk(session_, "Sign in to chat")) {
            return;
        }
        AppSession* shared = &session_;
        askText("Live chat", {}, "Say something", [shared, video = videoId_, channel = channelId_](const std::string& words) {
            if (words.empty()) {
                return;
            }
            account<core::Unit>(*shared, [shared, video, channel, words](const std::string& token) { return shared->youtube().sendChatMessage(video, channel, words, token); },
                                [](core::Result<core::Unit> done) { toast(done.ok() ? "Sent" : errorText(done.error())); });
        });
    }

    void dragStart(ui::Point at) override {
        following_ = false;
        FlexList::dragStart(at);
    }
    void dragEnd(ui::Point velocity) override {
        FlexList::dragEnd(velocity);
        following_ = atEnd();
    }

private:
    class Row : public ui::Box {
    public:
        Row() : ui::Box(ui::Axis::Column) {
            width = ui::SizeSpec::fill();
            padding = {8, kSide, 8, kSide};
            gap = 3;
            author_ = add<ui::Label>("", text(20, ui::FontWeight::SemiBold));
            author_->width = ui::SizeSpec::fill();
            text_ = add<ui::Label>("", text(24));
            text_->width = ui::SizeSpec::fill();
            text_->maxLines = 0;
        }
        void show(const youtube::ChatMessage& message) {
            author_->setText(message.amount.empty() ? message.author : message.author + " \xC2\xB7 " + message.amount);
            author_->color = message.amount.empty() ? ui::theme().textSecondary : ui::Color{0xF5, 0xC5, 0x18, 0xFF};
            text_->setText(message.text);
            text_->visible = !message.text.empty();
            markDirty();
        }

    private:
        ui::Label* author_;
        ui::Label* text_;
    };

    int count() override { return static_cast<int>(messages_.size()); }
    int kind(int index) override {
        (void)index;
        return 0;
    }
    bool wide(int index) override {
        (void)index;
        return true;
    }
    float height(int index, float width, ui::TextMetrics& metrics) override {
        if (!probe_) {
            probe_ = std::make_unique<Row>();
        }
        probe_->show(messages_[static_cast<std::size_t>(index)]);
        return ui::resolveSize(*probe_, {width, 1.0e6f}, metrics).height;
    }
    std::unique_ptr<ui::View> create(int kind) override {
        (void)kind;
        return std::make_unique<Row>();
    }
    void bind(ui::View& view, int index) override { static_cast<Row&>(view).show(messages_[static_cast<std::size_t>(index)]); }

    void fetch() {
        if (next_.empty()) {
            return;
        }
        if (platform::inBackground()) {
            if (ui::Application* app = ui::Application::current()) {
                app->after(3000, static_cast<const void*>(this), [this] { fetch(); });
            }
            return;
        }
        AppSession* session = &session_;
        const std::string token = next_;
        const core::CancelToken cancel = token_;
        run<core::Result<youtube::ChatPage>>(
            [session, token, cancel] { return session->youtube().liveChat(token, cancel); },
            [this](core::Result<youtube::ChatPage> page) {
                int wait = 4000;
                if (page.ok()) {
                    next_ = page.value().continuation;
                    wait = std::clamp(page.value().waitMs, 800, 10000);
                    for (const std::string& gone : page.value().removed) {
                        messages_.erase(std::remove_if(messages_.begin(), messages_.end(),
                                                       [&](const youtube::ChatMessage& m) { return m.id == gone; }),
                                        messages_.end());
                    }
                    for (youtube::ChatMessage& message : page.value().messages) {
                        if (!message.text.empty() || !message.amount.empty()) {
                            messages_.push_back(std::move(message));
                        }
                    }
                    if (messages_.size() > 300) {
                        messages_.erase(messages_.begin(), messages_.end() - 300);
                    }
                    reload();
                    if (following_) {
                        toEnd();
                    }
                }
                if (ui::Application* app = ui::Application::current()) {
                    app->after(static_cast<float>(wait), static_cast<const void*>(this), [this] { fetch(); });
                }
            });
    }

    AppSession& session_;
    std::string next_;
    std::string videoId_;
    std::string channelId_;
    std::vector<youtube::ChatMessage> messages_;
    std::unique_ptr<Row> probe_;
    bool following_ = true;
};

struct Cue {
    double start = 0;
    std::string text;
    bool heading = false;
};

double vttSeconds(const std::string& text) {
    double total = 0;
    double part = 0;
    double scale = 0;
    for (const char c : text) {
        if (digit(c)) {
            if (scale > 0) {
                total += (c - '0') * scale;
                scale /= 10;
            } else {
                part = part * 10 + (c - '0');
            }
        } else if (c == ':') {
            total = (total + part) * 60;
            part = 0;
        } else if (c == '.' || c == ',') {
            total += part;
            part = 0;
            scale = 0.1;
        } else {
            break;
        }
    }
    return total + part;
}

std::vector<Cue> parseVtt(const std::string& body) {
    std::vector<Cue> cues;
    std::size_t at = 0;
    double start = -1;
    std::string shown;
    const auto push = [&] {
        while (!shown.empty() && (shown.back() == ' ' || shown.back() == '\n')) {
            shown.pop_back();
        }
        if (start >= 0 && !shown.empty() && (cues.empty() || cues.back().text != shown)) {
            if (!cues.empty()) {
                const std::string& last = cues.back().text;
                const std::size_t cut = shown.find(last);
                if (cut == 0 && shown.size() > last.size()) {
                    shown = shown.substr(last.size());
                    while (!shown.empty() && shown.front() == ' ') {
                        shown.erase(shown.begin());
                    }
                } else if (last.size() >= shown.size() && last.compare(last.size() - shown.size(), shown.size(), shown) == 0) {
                    shown.clear();
                }
            }
            if (!shown.empty()) {
                cues.push_back({start, shown});
            }
        }
        shown.clear();
    };
    while (at < body.size()) {
        std::size_t end = body.find('\n', at);
        if (end == std::string::npos) {
            end = body.size();
        }
        std::string line = body.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.find("-->") != std::string::npos) {
            push();
            start = vttSeconds(line);
            continue;
        }
        if (line.empty() || start < 0) {
            continue;
        }
        std::string clean;
        bool tag = false;
        for (const char c : line) {
            if (c == '<') {
                tag = true;
            } else if (c == '>') {
                tag = false;
            } else if (!tag) {
                clean += c;
            }
        }
        const std::pair<const char*, const char*> names[] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&#39;", "'"}, {"&quot;", "\""}, {"&nbsp;", " "}};
        for (const auto& name : names) {
            for (std::size_t p = clean.find(name.first); p != std::string::npos; p = clean.find(name.first, p + 1)) {
                clean.replace(p, std::string(name.first).size(), name.second);
            }
        }
        if (!clean.empty()) {
            shown += (shown.empty() ? "" : " ") + clean;
        }
    }
    push();
    return cues;
}

class LineRow : public Tap {
public:
    LineRow() {
        width = ui::SizeSpec::fill();
        padding = {12, kSide, 12, kSide};
        gap = 18;
        crossAlign = ui::CrossAlign::Start;
        time_ = add<ui::Label>("", text(21, ui::FontWeight::SemiBold));
        time_->width = ui::SizeSpec::fixed(96);
        time_->color = ui::Color{0x3E, 0xA6, 0xFF, 0xFF};
        text_ = add<ui::Label>("", text(24));
        text_->width = ui::SizeSpec::fill();
        text_->maxLines = 0;
    }
    void show(double at, const std::string& line, bool now, bool heading) {
        time_->setText(clockText(at));
        time_->visible = !heading;
        text_->setText(line);
        text_->style = text(heading ? 26.0f : 24.0f, heading ? ui::FontWeight::Bold : ui::FontWeight::Regular);
        background = now ? faint() : ui::Color{0, 0, 0, 0};
        markDirty();
    }

private:
    ui::Label* time_;
    ui::Label* text_;
};

class LinesPanel : public FlexList, protected FlexList::Source, protected Jobs {
public:
    LinesPanel(SeekTo seek, std::function<double()> position) : seek_(std::move(seek)), position_(std::move(position)) {
        cardWidth = 100000;
        setSource(this);
    }
    void show(std::vector<Cue> cues) {
        cues_ = std::move(cues);
        now_ = -1;
        follow();
    }
    void draw(NVGcontext* vg) const override {
        FlexList::draw(vg);
        if (position_) {
            const_cast<LinesPanel*>(this)->follow();
        }
    }

protected:
    void follow() {
        const double at = position_ ? position_() : 0;
        int found = -1;
        for (std::size_t i = 0; i < cues_.size() && cues_[i].start <= at + 0.05; ++i) {
            found = static_cast<int>(i);
        }
        if (found != now_) {
            now_ = found;
            reload();
        }
    }
    int count() override { return cues_.empty() ? 1 : static_cast<int>(cues_.size()); }
    int kind(int index) override {
        (void)index;
        return cues_.empty() ? 1 : 0;
    }
    bool wide(int index) override {
        (void)index;
        return true;
    }
    float height(int index, float width, ui::TextMetrics& metrics) override {
        if (cues_.empty()) {
            return 90;
        }
        if (!probe_) {
            probe_ = std::make_unique<LineRow>();
        }
        const Cue& cue = cues_[static_cast<std::size_t>(index)];
        probe_->show(cue.start, cue.text, false, cue.heading);
        return ui::resolveSize(*probe_, {width, 1.0e6f}, metrics).height;
    }
    std::unique_ptr<ui::View> create(int kind) override {
        if (kind == 1) {
            return std::make_unique<MoreRow>();
        }
        return std::make_unique<LineRow>();
    }
    void bind(ui::View& view, int index) override {
        if (cues_.empty()) {
            static_cast<MoreRow&>(view).show(note_.empty(), note_);
            return;
        }
        auto& row = static_cast<LineRow&>(view);
        const Cue& cue = cues_[static_cast<std::size_t>(index)];
        row.show(cue.start, cue.text, index == now_ && !cue.heading, cue.heading);
        row.onPress = [this, at = cue.start] {
            if (seek_) {
                seek_(at);
            }
        };
    }

    SeekTo seek_;
    std::function<double()> position_;
    std::vector<Cue> cues_;
    std::string note_;
    int now_ = -1;
    std::unique_ptr<LineRow> probe_;
};

class TranscriptPanel : public LinesPanel {
public:
    TranscriptPanel(AppSession& session, const std::string& videoId, const std::string& url, SeekTo seek,
                    std::function<double()> position)
        : LinesPanel(std::move(seek), std::move(position)) {
        AppSession* shared = &session;
        const core::CancelToken cancel = token_;
        run<std::vector<Cue>>(
            [shared, videoId, url, cancel] {
                std::vector<Cue> cues;
                if (auto lines = shared->youtube().transcript(videoId, cancel); lines.ok()) {
                    for (const youtube::TranscriptLine& line : lines.value()) {
                        cues.push_back({line.start, core::withoutEmoji(line.text), line.heading});
                    }
                }
                if (!cues.empty() || url.empty()) {
                    return cues;
                }
                net::HttpRequest request;
                request.url = url;
                request.timeoutMs = 15000;
                request.maxBodyBytes = 8u * 1024 * 1024;
                auto reply = shared->http().send(request, {}, cancel);
                return reply.ok() && reply.value().status == 200 ? parseVtt(reply.value().body) : std::vector<Cue>{};
            },
            [this](std::vector<Cue> cues) {
                if (cues.empty()) {
                    note_ = "The transcript could not be loaded.";
                    reload();
                    return;
                }
                show(std::move(cues));
            });
    }
};

}  // namespace

std::vector<TextLink> linksIn(const std::string& text, std::size_t most) {
    std::vector<TextLink> links;
    std::set<std::string> known;
    for (std::size_t i = 0; i < text.size() && links.size() < most;) {
        if (text.compare(i, 8, "https://") == 0 || text.compare(i, 7, "http://") == 0) {
            std::size_t end = i;
            while (end < text.size() && static_cast<unsigned char>(text[end]) > 32 && text[end] != '"' && text[end] != '<' && text[end] != '>') {
                ++end;
            }
            std::string url = text.substr(i, end - i);
            while (!url.empty() && (url.back() == '.' || url.back() == ',' || url.back() == ')' || url.back() == '!' || url.back() == ';')) {
                url.pop_back();
            }
            if (known.insert(url).second) {
                links.push_back({url, url, -1});
            }
            i = end;
            continue;
        }
        if (text[i] == '#' && i + 1 < text.size() && std::isalpha(static_cast<unsigned char>(text[i + 1])) != 0 &&
            (i == 0 || std::isspace(static_cast<unsigned char>(text[i - 1])) != 0)) {
            std::size_t end = i + 1;
            while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) != 0 || text[end] == '_' || static_cast<unsigned char>(text[end]) >= 0x80)) {
                ++end;
            }
            const std::string tag = text.substr(i, end - i);
            if (known.insert(tag).second) {
                links.push_back({tag, tag, -1});
            }
            i = end;
            continue;
        }
        if (digit(text[i]) && (i == 0 || (!digit(text[i - 1]) && text[i - 1] != ':'))) {
            std::size_t end = i;
            const double seconds = timestampAt(text, i, end);
            if (seconds >= 0) {
                const std::string shown = text.substr(i, end - i);
                if (known.insert(shown).second) {
                    links.push_back({shown, {}, seconds});
                }
                i = end;
                continue;
            }
            while (i < text.size() && digit(text[i])) {
                ++i;
            }
            continue;
        }
        ++i;
    }
    return links;
}

std::unique_ptr<ui::View> makeCommentsPanel(AppSession& session, CommentSource source, SeekTo seek) {
    return std::make_unique<CommentsPanel>(session, std::move(source), std::move(seek));
}

CommentSource commentsOf(const Playback& playback) {
    CommentSource source;
    source.videoId = playback.id();
    if (playback.page()) {
        source.first = playback.page()->commentsContinuation;
        source.top = playback.page()->commentsTop;
        source.newest = playback.page()->commentsNewest;
    }
    return source;
}

std::unique_ptr<ui::View> makeChatPanel(AppSession& session, const std::string& continuation, const std::string& videoId,
                                        const std::string& channelId) {
    auto column = std::make_unique<ui::Box>(ui::Axis::Column);
    column->width = ui::SizeSpec::fill();
    column->height = ui::SizeSpec::fill();
    auto* list = column->add<ChatList>(session, continuation, videoId, channelId);
    auto* line = column->add<Tap>([list] { list->write(); });
    line->width = ui::SizeSpec::fill();
    line->margin = {10, kSide, 10, kSide};
    line->padding = {16, 20, 16, 20};
    line->cornerRadius = 30;
    line->background = faint();
    auto* hint = line->add<ui::Label>("Chat", text(23));
    hint->width = ui::SizeSpec::fill();
    hint->color = ui::theme().textSecondary;
    line->add<IconPicture>("send", 32.0f);
    return column;
}

std::unique_ptr<ui::View> makeChaptersPanel(Playback& playback, SeekTo seek, std::function<double()> position) {
    auto panel = std::make_unique<LinesPanel>(std::move(seek), std::move(position));
    std::vector<Cue> cues;
    if (playback.page()) {
        for (const youtube::Chapter& chapter : playback.page()->chapters) {
            cues.push_back({chapter.start, core::withoutEmoji(chapter.title)});
        }
    }
    panel->show(std::move(cues));
    return panel;
}

std::unique_ptr<ui::View> makeTranscriptPanel(AppSession& session, Playback& playback, SeekTo seek,
                                              std::function<double()> position) {
    const auto& captions = playback.streams().captions;
    std::size_t index = 0;
    const int chosen = playback.captionIndex();
    if (chosen >= 0) {
        index = static_cast<std::size_t>(chosen);
    } else {
        for (std::size_t i = 0; i < captions.size(); ++i) {
            if (captions[i].language.compare(0, 2, "en") == 0) {
                index = i;
                break;
            }
        }
    }
    return std::make_unique<TranscriptPanel>(session, playback.id(),
                                             captions.empty() ? std::string() : youtube::captionUrl(captions[index]),
                                             std::move(seek), std::move(position));
}

std::unique_ptr<ui::View> makeDescriptionPanel(AppSession& session, Playback& playback, SeekTo seek,
                                               std::function<void()> transcript) {
    auto column = std::make_unique<ui::Box>(ui::Axis::Column);
    column->width = ui::SizeSpec::fill();
    column->padding = {0, 0, 20, 0};
    column->gap = 18;
    auto* title = column->add<ui::Label>(playback.title(), text(28, ui::FontWeight::SemiBold));
    title->width = ui::SizeSpec::fill();
    title->maxLines = 0;
    title->margin = {0, kSide + 4, 0, kSide + 4};
    auto* numbers = column->add<ui::Box>(ui::Axis::Row);
    numbers->width = ui::SizeSpec::fill();
    numbers->padding = {6, kSide, 6, kSide};
    const auto number = [&](const std::string& value, const std::string& name) {
        if (value.empty()) {
            return;
        }
        auto* cell = numbers->add<ui::Box>(ui::Axis::Column);
        cell->width = ui::SizeSpec::fill();
        cell->crossAlign = ui::CrossAlign::Center;
        cell->gap = 3;
        auto* top = cell->add<ui::Label>(value, text(24, ui::FontWeight::SemiBold));
        top->width = ui::SizeSpec::fill();
        top->maxLines = 2;
        top->align = ui::TextAlign::Center;
        auto* under = cell->add<ui::Label>(name, text(20));
        under->color = ui::theme().textSecondary;
    };
    number(playback.likesText(), "Likes");
    if (playback.page()) {
        const std::string& views = playback.page()->viewsText;
        number(views.substr(0, views.find(' ')), "Views");
        number(playback.page()->dateText, "Published");
    }
    const std::string body = playback.streams().description;
    const std::vector<TextLink> links = linksIn(body, 40);
    if (!body.empty()) {
        auto* box = column->add<ui::Box>(ui::Axis::Column);
        box->width = ui::SizeSpec::fill();
        box->background = faint();
        box->cornerRadius = 18;
        box->margin = {0, kSide, 0, kSide};
        box->padding = ui::Insets::all(20);
        auto* label = box->add<ui::Label>(core::withoutEmoji(body), text(23));
        label->width = ui::SizeSpec::fill();
        label->maxLines = 0;
    }
    auto* chips = column->add<HScroll>();
    if (!playback.streams().captions.empty()) {
        chips->row()->add<Chip>("Transcript", [transcript] {
            closeSheet();
            if (transcript) {
                transcript();
            }
        }, "article");
    }
    chips->row()->add<Chip>("Copy", [body] { copyText(body); }, "content_copy");
    AppSession* shared = &session;
    for (const TextLink& link : links) {
        if (link.seconds < 0 && link.text[0] == '#') {
            chips->row()->add<Chip>(link.text, [shared, tag = link.text] {
                closeSheet();
                openHashtagPage(*shared, tag);
            });
        }
    }
    const auto row = [&](const std::string& icon, const std::string& name, const std::string& note,
                         std::function<void()> press) { column->add<MenuRow>(icon, name, note, std::move(press)); };
    if (playback.page() && !playback.page()->chapters.empty()) {
        for (const youtube::Chapter& chapter : playback.page()->chapters) {
            row("play_arrow", core::withoutEmoji(chapter.title), clockText(chapter.start), [seek, at = chapter.start] { seek(at); });
        }
    } else {
        for (const TextLink& link : links) {
            if (link.seconds >= 0) {
                row("play_arrow", link.text, "", [seek, at = link.seconds] { seek(at); });
            }
        }
    }
    if (playback.page()) {
        for (const youtube::InfoCard& card : playback.page()->cards) {
            row("info", core::withoutEmoji(card.title), core::withoutEmoji(card.subtitle), [shared, card] {
                closeSheet();
                youtube::Video item;
                item.title = card.title;
                if (!card.videoId.empty()) {
                    item.id = card.videoId;
                    play(*shared, item);
                } else if (!card.playlistId.empty()) {
                    item.id = card.playlistId;
                    item.playlist = true;
                    openPlaylistPage(*shared, item);
                } else if (!card.channelId.empty()) {
                    openChannelPage(*shared, card.channelId, card.title);
                } else {
                    openLink(*shared, card.url);
                }
            });
        }
    }
    for (const TextLink& link : links) {
        if (link.seconds < 0 && link.text[0] != '#') {
            row("link", link.text, "", [shared, url = link.target] {
                closeSheet();
                openLink(*shared, url);
            });
        }
    }
    return column;
}

}  // namespace playtube::app::phone
