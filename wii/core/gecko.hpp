// SPDX-FileCopyrightText: 2026 RiftWii contributors
// SPDX-FileCopyrightText: WiiFlow Lite contributors <https://github.com/Fledge68/WiiFlow_Lite>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>

// Debug output over a USB Gecko in memory card slot B (Dolphin emulates
// one on TCP port 55020: tools/dolphin/gecko_log.py), for developers.
// Settings > USB Gecko log ("usb_gecko_log = on") starts it: logf's lines
// then reach the PC as they are logged, and so does whatever libogc and
// the libraries print to stdout or stderr while the menu owns the screen.
// The send runs with interrupts off, as WiiFlow Lite's
// source/gecko/gecko.cpp does, so a line is never split by another
// thread's.
namespace riftwii::wii {

// Looks for the USB Gecko and, when it answers, turns the output on and
// copies stdout and stderr to it (they still reach the screen). False,
// with nothing changed, when no USB Gecko is in slot B. Calling it again
// only looks again.
bool GeckoStart();
// Whether GeckoStart found one, and the PC still reads it: the output
// turns itself off when a line can't be sent.
bool GeckoActive();
// The text console points stdout at itself when it starts; this copies
// it to the USB Gecko again, when the output is on.
void GeckoRetakeStdout();
// Whether what stdout prints is left out of the USB Gecko: logf sends its
// lines itself, with their time, and leaves its screen copy out.
void GeckoLeaveOutStdout(bool leave_out);
// Sends `text` as it is (no line ending added); nothing while inactive.
void GeckoWrite(const char* text, std::size_t length);

#ifdef RIFTWII_TEST_BUILD
// The other way, for a PC steering the menu (wii/menu/guiscript.hpp, "live").
// Reads what the PC sent, up to `size` bytes, without waiting. Bytes from
// the PC mean something reads there: an output that turned itself off
// starts again.
std::size_t GeckoRead(char* out, std::size_t size);
// Sends all of `data`, waiting for the PC to take it, up to `timeout_ms`
// without a byte moving. False when it gave up. Other threads' lines are
// left out of the USB Gecko meanwhile, never put in the middle.
bool GeckoSendAll(const char* data, std::size_t size, unsigned timeout_ms);
#endif

// Whether a USB Gecko answers in slot (EXI channel) 0 (A) or 1 (B). Probes
// the slot; for the WiiRD debugger's choice of handler at a launch.
bool GeckoInSlot(int slot);

}  // namespace riftwii::wii
