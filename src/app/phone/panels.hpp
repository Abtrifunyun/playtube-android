#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/phone/phone.hpp"
#include "app/phone/playback.hpp"

namespace playtube::app::phone {

using SeekTo = std::function<void(double)>;

struct CommentSource {
    std::string videoId;
    std::string first;
    std::string top;
    std::string newest;
    bool post = false;
};

std::unique_ptr<ui::View> makeCommentsPanel(AppSession& session, CommentSource source, SeekTo seek);
CommentSource commentsOf(const Playback& playback);
std::unique_ptr<ui::View> makeDescriptionPanel(AppSession& session, Playback& playback, SeekTo seek,
                                               std::function<void()> transcript);
std::unique_ptr<ui::View> makeChaptersPanel(Playback& playback, SeekTo seek, std::function<double()> position);
std::unique_ptr<ui::View> makeChatPanel(AppSession& session, const std::string& continuation, const std::string& videoId,
                                        const std::string& channelId);
std::unique_ptr<ui::View> makeTranscriptPanel(AppSession& session, Playback& playback, SeekTo seek,
                                              std::function<double()> position);

struct TextLink {
    std::string text;
    std::string target;
    double seconds = -1;
};
std::vector<TextLink> linksIn(const std::string& text, std::size_t most);

}  // namespace playtube::app::phone
