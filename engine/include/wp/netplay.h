#pragma once

#include <cstdint>

#include "wp/frame_input.h"

namespace wp::netplay {

bool configured();
void start();
bool active();
uint32_t slot();
uint32_t players();
void publish(uint64_t frame, const frame_input::Packed& input);
void wait_remote(uint64_t frame, uint32_t channel, frame_input::Packed& out);
void frame_done(uint64_t frame);

}
