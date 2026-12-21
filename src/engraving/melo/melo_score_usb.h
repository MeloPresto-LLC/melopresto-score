// SPDX-License-Identifier: GPL-3.0-only
#pragma once

extern "C" {
/// JSON request/reply entry point for the Score USB transport crate
/// (`melo-score-usb`): usbmuxd probing, USB-MIDI ScoreWire SysEx framing and
/// reassembly, the 5-state transport machine, and the 6-OS-pair diagnostic
/// catalogue. Free every non-null reply with `melo_score_usb_free`.
char* melo_score_usb_request(const char* request);
void melo_score_usb_free(char* value);
}
