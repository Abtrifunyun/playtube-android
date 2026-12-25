#pragma once

#include <cstdint>
#include <string>

#include "net/url.hpp"

namespace playtube::youtube::proto {

class Message {
public:
    Message& number(int field, std::uint64_t value) {
        varint(static_cast<std::uint64_t>(field) << 3);
        varint(value);
        return *this;
    }
    Message& text(int field, const std::string& value) {
        varint((static_cast<std::uint64_t>(field) << 3) | 2u);
        varint(value.size());
        bytes_ += value;
        return *this;
    }
    Message& message(int field, const Message& value) { return text(field, value.bytes_); }
    const std::string& bytes() const { return bytes_; }

private:
    void varint(std::uint64_t value) {
        while (value >= 0x80u) {
            bytes_ += static_cast<char>(static_cast<unsigned char>((value & 0x7fu) | 0x80u));
            value >>= 7;
        }
        bytes_ += static_cast<char>(static_cast<unsigned char>(value));
    }

    std::string bytes_;
};

inline std::string base64(const std::string& bytes, bool urlSafe = false) {
    static const char* const kPlain = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static const char* const kUrl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    const char* const alphabet = urlSafe ? kUrl : kPlain;
    std::string out;
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const auto byteAt = [&](std::size_t at) -> unsigned {
            return at < bytes.size() ? static_cast<unsigned char>(bytes[at]) : 0u;
        };
        const unsigned group = (byteAt(i) << 16) | (byteAt(i + 1) << 8) | byteAt(i + 2);
        out += alphabet[(group >> 18) & 63u];
        out += alphabet[(group >> 12) & 63u];
        out += i + 1 < bytes.size() ? alphabet[(group >> 6) & 63u] : '=';
        out += i + 2 < bytes.size() ? alphabet[group & 63u] : '=';
    }
    return out;
}

inline std::string params(const Message& message) { return net::urlEncode(base64(message.bytes(), true)); }

}  // namespace playtube::youtube::proto
