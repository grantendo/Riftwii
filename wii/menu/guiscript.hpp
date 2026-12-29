// SPDX-FileCopyrightText: 2026 RiftWii contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

// Scripted input for checking the menu without hands on a controller (in
// Dolphin, for instance). Test builds only (make -f Makefile.wii TEST=1):
// a release build logs that it ignored the file and plays nothing. When
// sd:/riftwii/guiscript.txt exists the menu reads it at start and plays it
// on channel 0, one command per line:
//
//   wait <frames>        let the menu run
//   point <x> <y>        aim the pointer there (stays until nopoint)
//   nopoint              take the pointer away (the D-pad focus shows)
//   press <button>       one press: A B PLUS MINUS 1 2 HOME UP DOWN LEFT RIGHT
//   hold <button>        press and keep holding it (until release)
//   release              let go of held buttons
//   glide <x> <y> <n>    move the pointer there over n frames (a drag, with hold)
//   shot <path>          save the screen as a 24-bit BMP (sd:/...)
//   gcpress <A|B>        press a GameCube button on port 1 for one frame
//   slowmo <factor>      stretch the menu transitions
//   mem <label>          log memory use under this label
//   poweroff             the console's power button. As the last line it ends
//                        a Dolphin run: Dolphin closes and writes the SD
//                        folder back, so nobody waits longer than needed
//   failnext             the next launch fails at once (tests the way back)
//   crash                a trap instruction (tests wii/core/crash.cpp)
//   launchshots          save the launch screen at each progress stage
//                        while the card is up (sd:/riftwii/launch_<n>.bmp)
//
//   live                 then take these commands from a PC, over a USB Gecko
//                        in slot B (riftwii/livelink.hpp), until the menu
//                        ends. Also from the PC only: "shot" with no path
//                        sends the screen, "open <game ID>" opens a game's
//                        page from Home ("open disc" the disc's), "hello"
//                        says what is running (the protocol, the version,
//                        the screen's size, a number that differs after each
//                        start of RiftWii, why it started, GuiScriptMenu's
//                        state and the screen's name), "why" sends what
//                        RiftWii says about its start, "crashlog" the record
//                        of the last game's crash. A game that crashes while a
//                        PC steers brings RiftWii back by itself: through its
//                        channel, or with "live restart" by restarting the
//                        console, for Priiloader's autoboot
//
// After a restart (wii/core/restart.hpp) the menu reads guiscript-restart.txt
// instead, so a script that crashes on purpose does not run again. Without
// that file only guiscript.txt's "live" is taken over, so a PC goes on
// steering after a launch that failed or a crash of RiftWii's own.
// Nothing happens when the file is absent.
namespace riftwii::wii {

bool GuiScriptLoad(const char* path);
// After the pads are read: overrides channel 0 with the script's pointer
// and presses.
void GuiScriptApply();
// After each rendered frame: advances waits, takes screenshots of `xfb`
// (the YUYV frame just shown, `width` x `height`).
void GuiScriptAfterFrame(const void* xfb, int width, int height);
// Whether the script asked the next launch to fail (failnext).
bool GuiScriptFailLaunch();
// Whether the script pressed the power button (poweroff).
bool GuiScriptPowerOff();
#ifdef RIFTWII_TEST_BUILD
// The "live" of a script file, and nothing else of it.
void GuiScriptLoadLive(const char* path);
// The menu's part of "live". Whether a PC can steer.
bool GuiScriptLive();
// Whether a crashed game restarts the whole console ("live restart").
bool GuiScriptLiveRestart();
// The screen being shown (ScreenName's text), and whether the menu is
// leaving there, for a launch or out of RiftWii.
void GuiScriptScreen(const char* name, bool leaving);
// Before GuiScriptAfterFrame: what is open over the screen, and whether the
// menu is at work rather than waiting for the player. From both, and from the
// frames since the last press, comes the state that "hello" says:
//   busy      it goes on by itself: ask again
//   question  a box or page that B closes waits for an answer
//   message   a box with only an OK (+ presses it)
//   idle      the screen itself waits for the player
enum class ScriptBox { None, Question, Message, Working };
void GuiScriptMenu(ScriptBox box, bool at_work);
// Whether a PC's command came since the last call: the menu is in use.
bool GuiScriptLiveWoke();
// The frame's presses reached nothing, as a new screen was still arriving:
// a PC's are given again in the next frame.
void GuiScriptNotSeen();
// The game "open" looks for, or empty. Home answers in every frame until A is
// pressed on it, with the GUI thread halted: where the game's tile is now (a
// scan may move it), or that every drive was read and it is not there.
std::string GuiScriptWantedGame();
void GuiScriptGameAt(float x, float y);
void GuiScriptNoGame();
#endif
// The crash screen, saved as sd:/riftwii/crashscreen.bmp when a script
// was loaded (Dolphin's frame dump misses screens drawn without GX).
void GuiScriptCrashShot(const void* xfb, int width, int height);
// A launch stage at `percent` (wii/launch/progress.cpp), when launchshots is on.
void GuiScriptLaunchShot(int percent, const void* xfb, int width, int height);

}  // namespace riftwii::wii
