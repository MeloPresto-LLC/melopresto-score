// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>

extern "C" {
char* melo_score_link_arm(const char* address, double generator_cents, double period_cents, double reference_frequency_hz);
char* melo_score_link_advertise(std::uint64_t handle, const char* device_name);
char* melo_score_link_poll(std::uint64_t handle);
std::int32_t melo_score_link_send(std::uint64_t handle, const std::uint8_t* bytes, std::size_t length);
void melo_score_link_close(std::uint64_t handle);
void melo_score_link_free(char* value);
}
