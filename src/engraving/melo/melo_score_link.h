// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>

extern "C" {
char* melo_score_link_arm(const char* address, double generator_cents, double period_cents, double reference_frequency_hz);
/// Adopts an already-connected usbmuxd tunnel socket (`socket_handle >= 0`) and
/// arms the shipping TLS 1.3 + pairing-secret endpoint on it. Pass
/// `is_unix_socket = 1` for `/var/run/usbmuxd` (macOS/Linux) and `0` for TCP
/// (`127.0.0.1:27015` on Windows). Ownership of `socket_handle` transfers into
/// Rust on call, including on validation error.
char* melo_score_link_usb_arm(std::int64_t socket_handle, std::uint8_t is_unix_socket, std::uint16_t jammer_port, double generator_cents,
                              double period_cents, double reference_frequency_hz);
char* melo_score_link_advertise(std::uint64_t handle, const char* device_name);
char* melo_score_link_poll(std::uint64_t handle);
std::int32_t melo_score_link_send(std::uint64_t handle, const std::uint8_t* bytes, std::size_t length);
void melo_score_link_close(std::uint64_t handle);
void melo_score_link_free(char* value);
}
