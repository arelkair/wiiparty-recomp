#include "wp/button_prompts.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <iterator>

#include "../gpu/gx_render_common.h"
#include "wp/custom_textures.h"
#include "wp/gamepad.h"
#include "wp/input.h"
#include "wp/log.h"
#include "wp/settings.h"

namespace wp::button_prompts {

namespace {

struct Known {
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint64_t hash;
    keymap::Action action;
    const char* name;
};

constexpr Known kKnown[] = {
    {32, 32, 3, 0xddcdfc4426231b66ull, keymap::Action::A, "A"},
    {32, 36, 5, 0x33caa6f6eb2cf122ull, keymap::Action::A, "A"},
    {24, 32, 3, 0xe6abf85f1b490ae2ull, keymap::Action::B, "B"},
    {32, 40, 5, 0xbbb97a3a078ce2c9ull, keymap::Action::B, "B"},
    {32, 36, 6, 0x05d7a364620bc4e8ull, keymap::Action::One, "1"},
    {32, 36, 6, 0x62e26066b2046877ull, keymap::Action::Two, "2"},
};

struct Region {
    uint32_t left;
    uint32_t top;
    uint32_t right;
    uint32_t bottom;
    keymap::Action action;
    bool on_white;
};

struct Composite {
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint64_t hash;
    const char* name;
    Region regions[2];
};

constexpr Composite kComposites[] = {
    {64, 32, 2, 0xf94349fd030a2e67ull, "text A and B", {{3, 4, 29, 28, keymap::Action::A, false}, {38, 4, 59, 28, keymap::Action::B, false}}},
    {128, 80, 2, 0x6917ffb046f4d380ull, "bubble A and B", {{15, 19, 49, 52, keymap::Action::A, true}, {82, 18, 112, 52, keymap::Action::B, true}}},
    {32, 64, 5, 0x0f2f171757ee63a6ull, "text 1 and 2", {{2, 1, 30, 29, keymap::Action::One, false}, {2, 34, 30, 62, keymap::Action::Two, false}}},
    {128, 64, 2, 0x36acacbde1d307baull, "text - and +", {{4, 4, 61, 60, keymap::Action::Minus, false}, {68, 4, 125, 60, keymap::Action::Plus, false}}},
};

struct Short {
    const char* key;
    const char* label;
};

constexpr Short kShort[] = {
    {"Backspace", "Bksp"},  {"Escape", "Esc"},       {"LeftShift", "Shift"},  {"RightShift", "Shift"},  {"LeftCtrl", "Ctrl"},
    {"RightCtrl", "Ctrl"},  {"LeftAlt", "Alt"},      {"RightAlt", "Alt"},     {"CapsLock", "Caps"},     {"PageUp", "PgUp"},
    {"PageDown", "PgDn"},   {"Delete", "Del"},       {"Insert", "Ins"},       {"NumPlus", "Num+"},      {"NumMinus", "Num-"},
    {"NumMultiply", "Num*"}, {"NumDivide", "Num/"},  {"NumPeriod", "Num."},   {"Plus", "+"},            {"Minus", "-"},
    {"Comma", ","},         {"Period", "."},         {"Slash", "/"},          {"Semicolon", ";"},       {"Quote", "'"},
    {"Backquote", "`"},     {"LeftBracket", "["},    {"RightBracket", "]"},   {"Backslash", "\\"},      {"Up", "\xE2\x86\x91"},
    {"Down", "\xE2\x86\x93"}, {"Left", "\xE2\x86\x90"}, {"Right", "\xE2\x86\x92"}, {"WheelUp", "Wheel\xE2\x86\x91"}, {"WheelDown", "Wheel\xE2\x86\x93"},
    {"MouseX1", "X1"},      {"MouseX2", "X2"},
};

constexpr int kMouseLeft = 0x01;
constexpr int kMouseRight = 0x02;
constexpr int kMouseMiddle = 0x04;

bool enabled() {
    static const settings::LiveFlag value("input.button_prompts", "WP_BUTTON_PROMPTS");
    return value() && !gamepad::connected(0);
}

std::atomic<uint32_t> g_logged{0};

}

std::string short_name(const std::string& key) {
    for (const Short& entry : kShort) {
        if (key == entry.key) {
            return entry.label;
        }
    }
    return key;
}

options::KeyPrompt prompt_for(const keymap::Bindings& bindings, keymap::Action action) {
    options::KeyPrompt prompt;
    const std::vector<int>& codes = bindings.of(action);
    for (int code : codes) {
        if (code == kMouseLeft || code == kMouseRight || code == kMouseMiddle) {
            prompt.mouse = code == kMouseLeft ? 0 : code == kMouseRight ? 1 : 2;
            return prompt;
        }
    }
    if (!codes.empty()) {
        prompt.label = short_name(keymap::key_name(codes.front()));
    }
    return prompt;
}

uint32_t blend(uint32_t below, uint32_t above) {
    uint32_t alpha = above >> 24;
    uint32_t result = 0;
    for (int shift = 0; shift < 24; shift += 8) {
        uint32_t mixed = (((below >> shift) & 0xFF) * (255 - alpha) + ((above >> shift) & 0xFF) * alpha + 127) / 255;
        result |= mixed << shift;
    }
    uint32_t out_alpha = alpha + ((below >> 24) * (255 - alpha) + 127) / 255;
    return result | (out_alpha << 24);
}

uint32_t argb_to_rgba(uint32_t argb) {
    return ((argb >> 16) & 0xFF) | (argb & 0xFF00) | ((argb & 0xFF) << 16) | (argb & 0xFF000000);
}

bool replace_composite(const Composite& composite, const uint8_t* data, std::vector<uint32_t>& pixels, uint32_t& out_width, uint32_t& out_height) {
    std::vector<uint32_t> original = gx::render::decode_texture(data, composite.width, composite.height, composite.format, nullptr, 0);
    uint32_t padded = composite.width;
    if (original.size() < static_cast<size_t>(padded) * composite.height) {
        return false;
    }
    out_width = composite.width * kScale;
    out_height = composite.height * kScale;
    pixels.assign(static_cast<size_t>(out_width) * out_height, 0);
    for (uint32_t y = 0; y < out_height; y++) {
        for (uint32_t x = 0; x < out_width; x++) {
            pixels[static_cast<size_t>(y) * out_width + x] = original[static_cast<size_t>(y / kScale) * padded + x / kScale];
        }
    }
    const keymap::Bindings& bindings = input::bindings();
    bool changed = false;
    for (const Region& region : composite.regions) {
        options::KeyPrompt prompt = prompt_for(bindings, region.action);
        uint32_t width = (region.right - region.left) * kScale;
        uint32_t height = (region.bottom - region.top) * kScale;
        options::Image image = options::render_key_prompt(prompt, static_cast<int>(width), static_cast<int>(height));
        if (image.pixels.empty()) {
            continue;
        }
        uint32_t margin = region.on_white ? 0 : kScale;
        uint32_t clear_left = region.left * kScale > margin ? region.left * kScale - margin : 0;
        uint32_t clear_top = region.top * kScale > margin ? region.top * kScale - margin : 0;
        uint32_t clear_right = std::min(out_width, region.right * kScale + margin);
        uint32_t clear_bottom = std::min(out_height, region.bottom * kScale + margin);
        for (uint32_t y = clear_top; y < clear_bottom; y++) {
            for (uint32_t x = clear_left; x < clear_right; x++) {
                pixels[static_cast<size_t>(y) * out_width + x] = region.on_white ? 0xFFFFFFFFu : 0;
            }
        }
        for (uint32_t y = 0; y < height; y++) {
            for (uint32_t x = 0; x < width; x++) {
                uint32_t& target = pixels[static_cast<size_t>(region.top * kScale + y) * out_width + region.left * kScale + x];
                target = blend(target, argb_to_rgba(image.pixels[static_cast<size_t>(y) * width + x]));
            }
        }
        changed = true;
    }
    if (changed && !(g_logged.fetch_or(1u << (8 + (&composite - kComposites))) & (1u << (8 + (&composite - kComposites))))) {
        log::write("video", "button prompts drawn into %s", composite.name);
    }
    return changed;
}

uint64_t salt(uint32_t width, uint32_t height, uint32_t format) {
    for (const Composite& composite : kComposites) {
        if (composite.width == width && composite.height == height && composite.format == format) {
            return enabled() ? (static_cast<uint64_t>(settings::revision()) + 1) * 0x9E3779B97F4A7C15ull : 0;
        }
    }
    for (const Known& known : kKnown) {
        if (known.width == width && known.height == height && known.format == format) {
            return enabled() ? (static_cast<uint64_t>(settings::revision()) + 1) * 0x9E3779B97F4A7C15ull : 0;
        }
    }
    return 0;
}

bool replace(const uint8_t* data, size_t size, uint32_t width, uint32_t height, uint32_t format, std::vector<uint32_t>& pixels, uint32_t& out_width,
             uint32_t& out_height) {
    if (!data || !enabled() || salt(width, height, format) == 0) {
        return false;
    }
    uint64_t hash = gx::custom_textures::xxh64(data, size);
    for (const Composite& composite : kComposites) {
        if (composite.width == width && composite.height == height && composite.format == format && composite.hash == hash) {
            return replace_composite(composite, data, pixels, out_width, out_height);
        }
    }
    for (size_t index = 0; index < std::size(kKnown); index++) {
        const Known& known = kKnown[index];
        if (known.width != width || known.height != height || known.format != format || known.hash != hash) {
            continue;
        }
        options::KeyPrompt prompt = prompt_for(input::bindings(), known.action);
        options::Image image = options::render_key_prompt(prompt, static_cast<int>(width * kScale), static_cast<int>(height * kScale));
        if (image.pixels.empty()) {
            return false;
        }
        pixels.resize(image.pixels.size());
        for (size_t i = 0; i < pixels.size(); i++) {
            uint32_t argb = image.pixels[i];
            pixels[i] = ((argb >> 16) & 0xFF) | (argb & 0xFF00) | ((argb & 0xFF) << 16) | (argb & 0xFF000000);
        }
        out_width = image.width;
        out_height = image.height;
        if (!(g_logged.fetch_or(1u << index) & (1u << index))) {
            log::write("video", "button prompt %s shows %s", known.name, prompt.mouse >= 0 ? "a mouse button" : prompt.label.c_str());
        }
        return true;
    }
    return false;
}

}
