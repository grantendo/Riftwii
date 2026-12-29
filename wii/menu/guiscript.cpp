// SPDX-FileCopyrightText: 2026 RiftWii contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "guiscript.hpp"
#include "transition.hpp"

#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#include <wiiuse/wpad.h>

#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "gecko.hpp"
#include "input.h"
#include "libwiigui/gui.h"
#include "log.hpp"
#include "memlimits.hpp"
#include "restart.hpp"
#include "riftwii/livelink.hpp"
#include "riftwii/shotfile.hpp"
#include "riftwii/textlines.hpp"
#include "skin.hpp"
#include "textfile.hpp"
#ifdef RIFTWII_TEST_BUILD
#include "reportsend.hpp"
#endif

namespace riftwii::wii {
namespace {

std::vector<std::string> g_lines;
std::size_t g_next = 0;
bool g_active = false;
int g_wait = 0;
bool g_pointing = false;
float g_x = 0, g_y = 0;
u32 g_press = 0;
int g_press_frames = 0;
// gcpress: a GameCube controller's button on port 1, for one frame.
u16 g_pad_press = 0;
int g_pad_press_frames = 0;
u32 g_held = 0, g_held_new = 0;
// The new presses GuiScriptApply gave the frame being made.
u32 g_given = 0, g_given_held = 0;
u16 g_given_pad = 0;
float g_from_x = 0, g_from_y = 0, g_to_x = 0, g_to_y = 0;
int g_glide = 0, g_glide_frames = 0;

u32 ButtonNamed(const std::string& name) {
    if (name == "A") return WPAD_BUTTON_A;
    if (name == "B") return WPAD_BUTTON_B;
    if (name == "PLUS") return WPAD_BUTTON_PLUS;
    if (name == "MINUS") return WPAD_BUTTON_MINUS;
    if (name == "1") return WPAD_BUTTON_1;
    if (name == "2") return WPAD_BUTTON_2;
    if (name == "HOME") return WPAD_BUTTON_HOME;
    if (name == "UP") return WPAD_BUTTON_UP;
    if (name == "DOWN") return WPAD_BUTTON_DOWN;
    if (name == "LEFT") return WPAD_BUTTON_LEFT;
    if (name == "RIGHT") return WPAD_BUTTON_RIGHT;
    return 0;
}

u8 Clamp(float v) { return static_cast<u8>(v < 0 ? 0 : v > 255 ? 255 : v); }

// YUYV (two pixels share U and V) to a bottom-up 24-bit BMP.
void Shot(const std::string& path, const void* xfb, int width, int height) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        logf("guiscript: cannot write %s\n", path.c_str());
        return;
    }
    const int row = width * 3, pad = (4 - row % 4) % 4;
    const u32 image = static_cast<u32>((row + pad) * height);
    u8 header[54] = {'B', 'M'};
    const auto put32 = [&](int at, u32 v) {
        for (int i = 0; i < 4; ++i) header[at + i] = static_cast<u8>(v >> (8 * i));
    };
    put32(2, 54 + image);
    put32(10, 54);
    put32(14, 40);
    put32(18, static_cast<u32>(width));
    put32(22, static_cast<u32>(height));
    header[26] = 1;
    header[28] = 24;
    put32(34, image);
    std::fwrite(header, 1, sizeof(header), f);
    const u8* src = static_cast<const u8*>(xfb);
    std::vector<u8> line(static_cast<std::size_t>(row + pad), 0);
    for (int y = height - 1; y >= 0; --y) {
        const u8* p = src + static_cast<std::size_t>(y) * width * 2;
        for (int x = 0; x < width; x += 2) {
            const float u = p[x * 2 + 1] - 128.0f, v = p[x * 2 + 3] - 128.0f;
            for (int k = 0; k < 2; ++k) {
                const float yy = 1.164f * (p[x * 2 + k * 2] - 16.0f);
                u8* o = &line[static_cast<std::size_t>(x + k) * 3];
                o[0] = Clamp(yy + 2.018f * u);             // B
                o[1] = Clamp(yy - 0.391f * u - 0.813f * v); // G
                o[2] = Clamp(yy + 1.596f * v);             // R
            }
        }
        std::fwrite(line.data(), 1, line.size(), f);
    }
    std::fflush(f);
    fsync(fileno(f));  // the FAT too: nothing else may flush it before power-off
    std::fclose(f);
    logf("guiscript: saved %s\n", path.c_str());
}

bool g_fail_launch = false;
bool g_launch_shots = false;
bool g_power_off = false;

#ifdef RIFTWII_TEST_BUILD
// "live": after the file's own lines the menu takes them from a PC, over a
// USB Gecko in slot B (riftwii/livelink.hpp has the lines' form).
bool g_live = false;
bool g_live_restart = false;
LiveLines g_live_lines;
bool g_live_running = false;  // a PC's command whose frames are still passing
std::uint32_t g_live_number = 0;
std::string g_live_answer;  // what its "ok" says
const char* g_screen = "";  // ScreenName's, which last for good
bool g_leaving = false;      // GuiScriptScreen's
ScriptBox g_box = ScriptBox::None;  // GuiScriptMenu's
int g_calm_frames = 0;       // since the menu was last at work or had a press
constexpr int kCalmFrames = 30;  // the menu's thread has taken up a press by then
u32 g_live_start = 0;        // another number at each start of RiftWii
bool g_live_woke = false;

// "open": a game's page from Home, by the game's ID.
enum class Open { No, Find, Press, Arrive };
Open g_open = Open::No;
std::string g_open_game;
int g_open_frames = 0;
int g_open_still = 0;  // how long the pointer has been on the tile
int g_open_seen = 0;   // frames since Home last said where the tile is
bool g_open_missing = false;
constexpr int kOpenFindFrames = 30 * 60;    // a big drive's scan
constexpr int kOpenArriveFrames = 15 * 60;  // the page reads the game's packs first

// What "hello" says of the menu; guiscript.hpp has the meanings.
const char* MenuState() {
    if (g_calm_frames < kCalmFrames) return "busy";
    if (g_box == ScriptBox::Question) return "question";
    return g_box == ScriptBox::Message ? "message" : "idle";
}

// Why RiftWii started, in a word.
const char* StartReason() {
    switch (CurrentRestartNote().kind) {
        case RestartKind::None: return "fresh";
        case RestartKind::LaunchFailed: return "launch-failed";
        case RestartKind::Crashed: return "crashed";
        case RestartKind::ChannelDone: return "channel-installer";
        case RestartKind::BurnedDisc: return "burned-disc";
        case RestartKind::Theme: return "theme";
        case RestartKind::MenuFont: return "menu-font";
        case RestartKind::UsbCheck: return "usb-check";
        case RestartKind::SdRetry: return "sd-retry";
        case RestartKind::DiscCopy: return "disc-copy";
        case RestartKind::OutOfMemory: return "out-of-memory";
        case RestartKind::LaunchCancelled: return "launch-cancelled";
        case RestartKind::SettingsChanged: return "settings";
    }
    return "unknown";
}

void LiveStart() {
    if (!GeckoActive() && !GeckoStart()) {
        logf("guiscript: live: no USB Gecko answers in slot B\n");
        return;
    }
    g_live = true;
    g_live_start = static_cast<u32>(gettime());
    logf("guiscript: live: a PC on the USB Gecko in slot B can steer the menu\n");
}

void LiveAnswer(const char* how, const std::string& text) {
    // The new line first: a log line may have been left unfinished.
    const std::string line = std::string("\n") + kLiveMark + std::to_string(g_live_number) + " " + how +
                             (text.empty() ? "" : " ") + text + "\n";
    if (!GeckoSendAll(line.data(), line.size(), 2000)) logf("guiscript: live: the PC did not take the answer\n");
    g_live_running = false;
    g_live_answer.clear();
}

// A picture on its way to the PC: lines of base64, and what its "ok" says.
struct LivePicture {
    std::uint8_t block[kLiveDataBytes];
    std::size_t used = 0, sent = 0;
    uLong check = 0;
    bool taken = true;

    void flush() {
        if (used == 0 || !taken) return;
        // The new line first: a log line may have been left unfinished.
        std::string line = sent == 0 ? "\n" : "";
        line += kLiveMark;
        line += "data ";
        append_base64(line, block, used);
        line += '\n';
        check = crc32(check, block, static_cast<uInt>(used));
        sent += used;
        used = 0;
        taken = GeckoSendAll(line.data(), line.size(), 2000);
    }
    static bool sink(void* user, const std::uint8_t* data, std::size_t size) {
        LivePicture& p = *static_cast<LivePicture*>(user);
        while (size > 0 && p.taken) {
            const std::size_t take = std::min(size, kLiveDataBytes - p.used);
            std::memcpy(p.block + p.used, data, take);
            p.used += take;
            data += take;
            size -= take;
            if (p.used == kLiveDataBytes) p.flush();
        }
        return p.taken;
    }
};

// A text on its way to the PC, as a picture goes.
void LiveText(const std::string& text, std::string& error) {
    LivePicture sent;
    LivePicture::sink(&sent, reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    sent.flush();
    if (!sent.taken) {
        error = "the PC stopped taking the text";
        return;
    }
    char said[32];
    std::snprintf(said, sizeof(said), "%u %08lx", static_cast<unsigned>(sent.sent),
                  static_cast<unsigned long>(sent.check));
    g_live_answer = said;
}

// The frame just shown, as a PNG in the TV's shape. The menu stands still
// while it goes out.
void LiveShot(const void* xfb, int width, int height, std::string& error) {
    if (!xfb) {
        error = "there is no picture yet";
        return;
    }
    // Kept for the next picture; without room in MEM2 the heap's is tried.
    static void* work = skin::Mem2Alloc(PngWriter::work_bytes(), skin::Mem2Part::Screenshots);
    static LivePicture picture;
    picture = LivePicture{};
    const bool drawn = write_yuyv_png(static_cast<const std::uint8_t*>(xfb), static_cast<std::uint32_t>(width),
                                      static_cast<std::uint32_t>(height), static_cast<std::size_t>(width) * 2, false,
                                      skin::WideMenu(), LivePicture::sink, &picture, work);
    picture.flush();
    if (!picture.taken) {
        error = "the PC stopped taking the picture";
    } else if (!drawn) {
        error = "the picture could not be made (memory?)";
    } else {
        char text[32];
        std::snprintf(text, sizeof(text), "%u %08lx", static_cast<unsigned>(picture.sent),
                      static_cast<unsigned long>(picture.check));
        g_live_answer = text;
    }
}
#endif

// Runs one line. The frames it needs are left in g_wait and the press
// counters. What is wrong with it, or empty.
std::string RunLine(const std::string& script_line, const void* xfb, int width, int height) {
    WordReader words(script_line);
    std::string cmd;
    words.next(cmd);
    if (cmd.empty() || cmd[0] == '#') return {};
    if (cmd == "wait") {
        words.next(g_wait);
        if (!words) return "wait needs a number of frames";
    } else if (cmd == "point") {
        auto x = g_x, y = g_y;
        words.next(x);
        words.next(y);
        if (!words) return "point needs two numbers";
        g_x = x;
        g_y = y;
        g_pointing = true;
    } else if (cmd == "nopoint") {
        g_pointing = false;
    } else if (cmd == "press") {
        std::string name;
        words.next(name);
        g_press = ButtonNamed(name);
        if (!g_press) return "unknown button '" + name + "'";
        g_press_frames = 1;
        g_wait = 2;
    } else if (cmd == "gcpress") {
        std::string name;
        words.next(name);
        g_pad_press = name == "A" ? PAD_BUTTON_A : name == "B" ? PAD_BUTTON_B : 0;
        if (!g_pad_press) return "unknown GameCube button '" + name + "'";
        g_pad_press_frames = 1;
        g_wait = 2;
    } else if (cmd == "hold") {
        std::string name;
        words.next(name);
        const u32 b = ButtonNamed(name);
        if (!b) return "unknown button '" + name + "'";
        g_held_new |= b & ~g_held;
        g_held |= b;
        g_wait = 1;
    } else if (cmd == "release") {
        g_held = 0;
        g_wait = 1;
#ifdef RIFTWII_TEST_BUILD
        g_calm_frames = 0;
#endif
    } else if (cmd == "glide") {
        g_from_x = g_x;
        g_from_y = g_y;
        words.next(g_to_x);
        words.next(g_to_y);
        words.next(g_glide_frames);
        if (g_glide_frames < 1) g_glide_frames = 1;
        g_glide = 0;
        g_wait = g_glide_frames;
        if (!words) return "glide needs three numbers";
    } else if (cmd == "slowmo") {
        float factor = 1;
        words.next(factor);
        transition::SetSlowMotion(factor);
    } else if (cmd == "launchshots") {
        g_launch_shots = true;
    } else if (cmd == "failnext") {
        g_fail_launch = true;
    } else if (cmd == "poweroff") {
        logf("guiscript: pressing the power button\n");
        g_power_off = true;
    } else if (cmd == "crash") {
        logf("guiscript: crashing on purpose\n");
        asm volatile("trap");  // a program exception, in Dolphin too
    } else if (cmd == "mem") {
        std::string label;
        words.next(label);
        mem::LogUsage(label.empty() ? "guiscript" : label.c_str());
    } else if (cmd == "shot") {
        std::string path;
        words.next(path);
#ifdef RIFTWII_TEST_BUILD
        if (path.empty()) {  // to the PC that asked
            std::string error;
            if (g_live_running) LiveShot(xfb, width, height, error);
            else error = "shot needs a path in a script file";
            return error;
        }
#endif
        if (xfb) Shot(path, xfb, width, height);
#ifdef RIFTWII_TEST_BUILD
    } else if (cmd == "live") {
        std::string how;
        words.next(how);
        g_live_restart = how == "restart";
        LiveStart();
    } else if (cmd == "crashlog") {
        std::string text, error;
        if (GameCrashImported(text)) LiveText(text, error);
        else g_live_answer = "none";
        return error;
    } else if (cmd == "hello") {
        char text[128];
        std::snprintf(text, sizeof(text), "%d %s %d %d %08x %s %s ", kLiveProtocol, RIFTWII_VERSION, width, height,
                      static_cast<unsigned>(g_live_start), StartReason(), MenuState());
        g_live_answer = std::string(text) + g_screen;
    } else if (cmd == "why") {
        g_live_answer = CurrentRestartNote().message;
        std::replace(g_live_answer.begin(), g_live_answer.end(), '\n', ' ');  // an answer is one line
    } else if (cmd == "open") {
        words.next(g_open_game);
        if (g_open_game.empty()) return "open needs a game ID";
        if (std::strcmp(g_screen, "home") != 0) return std::string("not on Home, but on: ") + g_screen;
        g_open = Open::Find;
        g_open_frames = 0;
        g_open_missing = false;
#endif
    } else {
        return "unknown command '" + cmd + "'";
    }
    return {};
}

// Runs the file's lines until one needs frames to pass.
void Advance(const void* xfb, int width, int height) {
    while (g_active && g_wait <= 0 && g_press_frames == 0) {
        if (g_next >= g_lines.size()) {
#ifdef RIFTWII_TEST_BUILD
            if (g_live) return;
#endif
            logf("guiscript: done\n");
            g_active = false;
            g_pointing = false;
            return;
        }
        const std::string error = RunLine(g_lines[g_next++], xfb, width, height);
        if (!error.empty()) logf("guiscript: %s\n", error.c_str());
    }
}

#ifdef RIFTWII_TEST_BUILD
// One frame of "open". True while it goes on.
bool OpenTurn(std::string& error) {
    if (g_open == Open::No) return false;
    ++g_open_frames;
    if (g_open == Open::Find) {
        if (g_open_missing) error = "no such game on Home, or its filter hides it: " + g_open_game;
        else if (g_open_frames > kOpenFindFrames) error = "Home did not show the game in time (a message may be on screen): " + g_open_game;
    } else if (g_open == Open::Press) {
        // The menu put the pointer on the tile (GuiScriptGameAt); a few
        // frames for the tile to notice it, then A. Not while a box is open or
        // Home no longer has the tile there: A would press something else.
        ++g_open_seen;
        if (g_open_missing) error = "the game is not on Home any more: " + g_open_game;
        else if (g_open_frames > kOpenFindFrames) error = "the game's tile on Home could not be pressed (a message may be on screen): " + g_open_game;
        else if (++g_open_still >= 10 && g_open_seen <= 2 && g_box == ScriptBox::None && !transition::Busy()) {
            g_press = WPAD_BUTTON_A;
            g_press_frames = 1;
            g_open = Open::Arrive;
            g_open_frames = 0;
        }
    } else {
        if (std::strcmp(g_screen, "game") == 0 && g_calm_frames >= kCalmFrames) {
            g_live_answer = g_open_game;
            g_open = Open::No;
        } else if (g_open_frames > kOpenArriveFrames) {
            error = "pressed A on the game, but its page did not open; a message may be on screen";
        }
    }
    if (!error.empty()) g_open = Open::No;
    if (g_open == Open::No) g_pointing = false;
    return g_open != Open::No;
}

// A frame of the PC's commands, once the file's lines are done.
void LiveTurn(const void* xfb, int width, int height) {
    if (!g_live || g_next < g_lines.size() || g_wait > 0 || g_press_frames > 0 || g_pad_press_frames > 0) return;
    std::string error;
    if (g_live_running) {
        if (OpenTurn(error)) return;
        LiveAnswer(error.empty() ? "ok" : "error", error.empty() ? g_live_answer : error);
    }
    char bytes[128];
    const std::size_t got = GeckoRead(bytes, sizeof(bytes));
    g_live_lines.feed(bytes, got);
    LiveCommand command;
    if (!g_live_lines.next(command)) return;
    g_live_number = command.number;
    g_live_running = true;
    g_live_woke = true;
    if (command.error.empty()) command.error = RunLine(command.text, xfb, width, height);
    // Done at once, or wrong; the rest answers when its frames have passed.
    if (!command.error.empty()) LiveAnswer("error", command.error);
}
#endif

}  // namespace

bool GuiScriptFailLaunch() { return g_fail_launch; }

bool GuiScriptPowerOff() { return g_power_off; }

void GuiScriptLaunchShot(int percent, const void* xfb, int width, int height) {
    if (g_launch_shots) Shot("sd:/riftwii/launch_" + std::to_string(percent) + ".bmp", xfb, width, height);
}

void GuiScriptCrashShot(const void* xfb, int width, int height) {
    if (!g_lines.empty()) Shot("sd:/riftwii/crashscreen.bmp", xfb, width, height);
}

bool GuiScriptLoad(const char* path) {
#ifndef RIFTWII_TEST_BUILD
    // Scripted input belongs to the Dolphin harness, in test builds only
    // (make -f Makefile.wii TEST=1), as autorun does. In a release build a
    // script left from a test run, or one a pack's zip put on the card,
    // would press the player's buttons and write screenshots over any file
    // it names, saves included; it is named in the log and left alone.
    struct stat script_stat;
    if (stat(path, &script_stat) == 0 && S_ISREG(script_stat.st_mode))
        logf("%s ignored: scripted menu input is only in test builds (make -f Makefile.wii TEST=1)\n", path);
    return false;
#else
    std::string text;
    if (!ReadWholeFile(path, text)) return false;
    LineReader in(text);
    std::string line;
    while (in.next(line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        g_lines.push_back(line);
    }
    g_active = !g_lines.empty();
    logf("guiscript: %u line(s) from %s\n", static_cast<unsigned>(g_lines.size()), path);
    return g_active;
#endif
}

#ifdef RIFTWII_TEST_BUILD
void GuiScriptLoadLive(const char* path) {
    std::string text;
    if (!ReadWholeFile(path, text)) return;
    LineReader in(text);
    std::string line, live;
    while (in.next(line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // Read as RunLine does, spaces before and after it included.
        WordReader words(line);
        std::string command;
        if (words.next(command) && command == "live") live = line;
    }
    if (live.empty()) return;
    g_lines.assign(1, live);
    g_active = true;
    logf("guiscript: started again: only \"%s\" from %s\n", live.c_str(), path);
}
#endif

void GuiScriptApply() {
    g_given = g_given_held = 0;
    g_given_pad = 0;
    if (!g_active) return;
#ifdef RIFTWII_TEST_BUILD
    // Between a PC's commands the player's own controller works.
    if (g_live && g_next >= g_lines.size() && !g_pointing && g_held == 0 && g_held_new == 0 && g_press_frames == 0 &&
        g_pad_press_frames == 0 && g_glide_frames == 0)
        return;
#endif
    WPADData* w = userInput[0].wpad;
    if (!w) return;
    if (g_glide_frames > 0) {
        ++g_glide;
        const float t = static_cast<float>(g_glide) / g_glide_frames;
        g_x = g_from_x + (g_to_x - g_from_x) * t;
        g_y = g_from_y + (g_to_y - g_from_y) * t;
        if (g_glide >= g_glide_frames) g_glide_frames = 0;
    }
    if (g_pointing) {
        w->ir.valid = 1;
        w->ir.x = g_x;
        w->ir.y = g_y;
        w->ir.angle = 0;
    } else {
        w->ir.valid = 0;
    }
    w->btns_d = g_held_new;
    w->btns_h = g_held;
    g_given_held = g_held_new;
    g_held_new = 0;
    if (g_press_frames > 0) {
        w->btns_d |= g_press;
        w->btns_h |= g_press;
        g_given = g_press;
        --g_press_frames;
    }
    if (g_pad_press_frames > 0) {
        userInput[0].pad.btns_d |= g_pad_press;
        userInput[0].pad.btns_h |= g_pad_press;
        g_given_pad = g_pad_press;
        --g_pad_press_frames;
    }
}

void GuiScriptAfterFrame(const void* xfb, int width, int height) {
    if (!g_active) return;
    if (g_wait > 0) --g_wait;
    Advance(xfb, width, height);
#ifdef RIFTWII_TEST_BUILD
    LiveTurn(xfb, width, height);
#endif
}

#ifdef RIFTWII_TEST_BUILD
bool GuiScriptLive() { return g_live; }

bool GuiScriptLiveRestart() { return g_live_restart; }

void GuiScriptScreen(const char* name, bool leaving) {
    g_screen = name;
    g_leaving = leaving;
    g_calm_frames = 0;
}

void GuiScriptMenu(ScriptBox box, bool at_work) {
    g_box = box;
    const bool asks = box == ScriptBox::Question || box == ScriptBox::Message;
    const bool pressed = g_given || g_given_pad || g_given_held;
    if (at_work || pressed || box == ScriptBox::Working || (g_leaving && !asks)) g_calm_frames = 0;
    else if (g_calm_frames < kCalmFrames) ++g_calm_frames;
}

bool GuiScriptLiveWoke() {
    const bool woke = g_live_woke;
    g_live_woke = false;
    return woke;
}

void GuiScriptNotSeen() {
    if (!g_live_running) return;  // a file's presses keep to its own frames
    if (g_given) {
        g_press = g_given;
        g_press_frames = 1;
    }
    if (g_given_pad) {
        g_pad_press = g_given_pad;
        g_pad_press_frames = 1;
    }
    g_held_new |= g_given_held & g_held;
    if (g_given || g_given_pad || g_given_held) g_wait = 2;
}

std::string GuiScriptWantedGame() {
    return (g_open == Open::Find || g_open == Open::Press) && !g_open_missing ? g_open_game : std::string();
}

void GuiScriptGameAt(float x, float y) {
    if (g_open == Open::Find) g_open_frames = 0;
    if (g_open == Open::Find || x != g_x || y != g_y) g_open_still = 0;
    g_x = x;
    g_y = y;
    g_pointing = true;
    g_open_seen = 0;
    g_open = Open::Press;
}

void GuiScriptNoGame() { g_open_missing = true; }
#endif

}  // namespace riftwii::wii
