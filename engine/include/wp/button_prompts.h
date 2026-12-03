#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "wp/keymap.h"
#include "wp/options_window.h"

namespace wp::button_prompts {

constexpr uint32_t kScale = 4;

options::KeyPrompt prompt_for(const keymap::Bindings& bindings, keymap::Action action);
std::string short_name(const std::string& key);
uint64_t salt(uint32_t width, uint32_t height, uint32_t format);
bool replace(const uint8_t* data, size_t size, uint32_t width, uint32_t height, uint32_t format, std::vector<uint32_t>& pixels, uint32_t& out_width,
             uint32_t& out_height);

}
