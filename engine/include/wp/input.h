#pragma once

#include <cstdint>

#include "wp/keymap.h"

namespace wp::input {

constexpr uint32_t kButtonLeft = 0x0001;
constexpr uint32_t kButtonRight = 0x0002;
constexpr uint32_t kButtonDown = 0x0004;
constexpr uint32_t kButtonUp = 0x0008;
constexpr uint32_t kButtonPlus = 0x0010;
constexpr uint32_t kButtonTwo = 0x0100;
constexpr uint32_t kButtonOne = 0x0200;
constexpr uint32_t kButtonB = 0x0400;
constexpr uint32_t kButtonA = 0x0800;
constexpr uint32_t kButtonMinus = 0x1000;
constexpr uint32_t kButtonHome = 0x8000;
constexpr uint32_t kMotionShake = 0x10000;
constexpr uint32_t kMotionSwingUp = 0x20000;
constexpr uint32_t kMotionSwingDown = 0x40000;
constexpr uint32_t kMotionTiltLeft = 0x80000;
constexpr uint32_t kMotionTiltRight = 0x100000;
constexpr uint32_t kMotionTiltUp = 0x200000;
constexpr uint32_t kMotionTiltDown = 0x400000;
constexpr uint32_t kMotionSideways = 0x800000;

struct MouseMotionState {
    bool tracking = false;
    long x = 0;
    long y = 0;
    int64_t time = 0;
    uint32_t held = 0;
    int64_t until = 0;
};

uint32_t mouse_motion(MouseMotionState& state, bool active, long x, long y, int64_t now);

struct Sample {
    uint32_t buttons = 0;
    bool pointer_valid = false;
    float pointer_x = 0.0f;
    float pointer_y = 0.0f;
    bool motion_valid = false;
    float accel[3] = {0.0f, 0.0f, 1.0f};
};

bool connected(uint32_t channel);
bool local_connected(uint32_t channel);
Sample sample(uint32_t channel);
Sample local_sample(uint32_t channel);
double take_sample_seconds(uint32_t& calls);
bool wakes_remote(uint32_t channel);
void note_focus_lost();
void note_wheel(int delta);
const keymap::Bindings& bindings();
void set_blocked(bool blocked);

}
