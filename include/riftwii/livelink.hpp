// SPDX-FileCopyrightText: 2026 RiftWii contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// The lines a PC and a test build's menu send each other over a USB Gecko
// (wii/menu/guiscript.hpp, "live"). The log shares the way to the PC, so
// every answer starts with a word no log line starts with.
//
// To the Wii:   <number> <command>        (up to nine digits)
// To the PC:    @riftctl <number> ok [text]
//               @riftctl <number> error <text>
//               @riftctl data <base64>          (a PNG's bytes, before its "ok <size> <CRC-32>")
namespace riftwii {

constexpr int kLiveProtocol = 3;
constexpr const char* kLiveMark = "@riftctl ";
// Longer than any command; a line past it is noise or a wrong program.
constexpr std::size_t kLiveMaxLine = 256;
// A picture's bytes per line: 384 make 512 base64 characters.
constexpr std::size_t kLiveDataBytes = 384;

struct LiveCommand {
    std::uint32_t number = 0;
    std::string text;
    std::string error;  // why the line can't be run, empty when it can
};

// Puts the bytes a PC sent back together as lines, however they were cut up.
class LiveLines {
public:
    void feed(const char* bytes, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i) waiting_ += bytes[i];
    }

    // The next whole line. Empty lines are skipped: a PC sends one first,
    // to end whatever was left half sent before it.
    bool next(LiveCommand& out) {
        for (;;) {
            const std::size_t end = waiting_.find('\n');
            if (end == std::string::npos) {
                if (waiting_.size() > kLiveMaxLine) {
                    waiting_.clear();
                    dropping_ = true;
                }
                return false;
            }
            std::string line = waiting_.substr(0, end);
            waiting_.erase(0, end + 1);
            const bool cut = dropping_ || line.size() > kLiveMaxLine;
            dropping_ = false;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() && !cut) continue;
            out = LiveCommand{};
            if (cut) {
                out.error = "the line is too long";
                return true;
            }
            std::size_t at = 0;
            while (at < line.size() && line[at] >= '0' && line[at] <= '9' && at < 9)
                out.number = out.number * 10 + static_cast<std::uint32_t>(line[at++] - '0');
            if (at == 0 || at >= line.size() || line[at] != ' ') {
                out.number = 0;
                out.error = "a line is <number> <command>";
                return true;
            }
            out.text = line.substr(at + 1);
            return true;
        }
    }

private:
    std::string waiting_;
    bool dropping_ = false;
};

inline void append_base64(std::string& out, const std::uint8_t* bytes, std::size_t size) {
    static const char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (std::size_t i = 0; i < size; i += 3) {
        const std::size_t left = size - i;
        const std::uint32_t three = static_cast<std::uint32_t>(bytes[i]) << 16 |
                                    (left > 1 ? static_cast<std::uint32_t>(bytes[i + 1]) << 8 : 0u) |
                                    (left > 2 ? static_cast<std::uint32_t>(bytes[i + 2]) : 0u);
        out += kLetters[three >> 18 & 63];
        out += kLetters[three >> 12 & 63];
        out += left > 1 ? kLetters[three >> 6 & 63] : '=';
        out += left > 2 ? kLetters[three & 63] : '=';
    }
}

}  // namespace riftwii
