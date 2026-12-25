#pragma once

#include <string>
#include <vector>

namespace playtube::platform::bridge {

struct Message {
    std::string name;
    std::string text;
    std::string extra;
    double number = 0;
};

void send(const std::string& name, const std::string& text = {}, const std::string& extra = {}, double number = 0);
std::string ask(const std::string& name, const std::string& text = {});
std::vector<Message> take();

}  // namespace playtube::platform::bridge
