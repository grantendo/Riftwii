// SPDX-FileCopyrightText: 2026 RiftWii contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "riftwii/livelink.hpp"

#include <cstring>
#include <iostream>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL: " << what << '\n';
}
void feed(riftwii::LiveLines& lines, const char* text) { lines.feed(text, std::strlen(text)); }
std::string base64(const char* text) {
    std::string out;
    riftwii::append_base64(out, reinterpret_cast<const std::uint8_t*>(text), std::strlen(text));
    return out;
}
}  // namespace

int main() {
    using riftwii::LiveCommand;
    LiveCommand command;
    {
        riftwii::LiveLines lines;
        feed(lines, "\n12 pre");
        check(!lines.next(command), "half a line waits");
        feed(lines, "ss A\r\n13 shot\n");
        check(lines.next(command) && command.number == 12 && command.text == "press A" && command.error.empty(),
              "a line cut in two is put together, without its carriage return");
        check(lines.next(command) && command.number == 13 && command.text == "shot", "two lines in one go");
        check(!lines.next(command), "then nothing");
    }
    {
        riftwii::LiveLines lines;
        feed(lines, "press A\n7\n1234567890 x\n8 wait 5\n");
        for (int i = 0; i < 3; ++i)
            check(lines.next(command) && !command.error.empty() && command.number == 0, "a line with no usable number");
        check(lines.next(command) && command.number == 8 && command.error.empty(), "the next line still runs");
    }
    {
        riftwii::LiveLines lines;
        const std::string noise(1000, 'x');
        lines.feed(noise.data(), noise.size());
        check(!lines.next(command), "noise with no line end is not kept");
        lines.feed(noise.data(), 10);
        feed(lines, "\n9 hello\n");
        check(lines.next(command) && !command.error.empty(), "its line is refused");
        check(lines.next(command) && command.number == 9 && command.text == "hello", "the line after it runs");
    }
    check(base64("") == "" && base64("M") == "TQ==" && base64("Ma") == "TWE=" && base64("Man") == "TWFu" &&
              base64("Many") == "TWFueQ==",
          "base64 with every padding");
    if (failures == 0) std::cout << "livelink: all passed\n";
    return failures ? 1 : 0;
}
