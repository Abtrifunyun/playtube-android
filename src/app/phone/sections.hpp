#pragma once

#include <functional>
#include <string>

#include "app/phone/phone.hpp"
#include "youtube/models.hpp"

namespace playtube::app::phone {

void addSection(AppSession& session, ui::Box& body, const youtube::Section& section, std::function<void()> all);
void openItem(AppSession& session, const youtube::Video& item);
void openMix(AppSession& session, const youtube::Video& mix);
void openRadio(AppSession& session, const youtube::Video& video);
void openHashtagPage(AppSession& session, const std::string& tag);
void openSectionsPage(AppSession& session, const std::string& title, const std::string& browseId, const std::string& params);

}  // namespace playtube::app::phone
