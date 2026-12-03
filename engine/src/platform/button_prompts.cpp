#include "wp/button_prompts.h"

#include <array>
#include <atomic>
#include <iterator>

#include "wp/custom_textures.h"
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
    return value();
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

uint64_t salt(uint32_t width, uint32_t height, uint32_t format) {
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
