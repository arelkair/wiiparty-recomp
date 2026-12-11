#pragma once

#include <string>

#include "wp/options.h"

namespace wp::options {

bool menu_open();
void toggle_menu(void* window);
bool opens_menu(unsigned key);
std::string menu_key(void* window, unsigned key, bool repeat);
std::string menu_wheel(void* window, int delta);
std::string menu_click(void* window, int x, int y, bool right);
void menu_hover(void* window, int x, int y);
std::string poll_gamepads(void* window);
void refresh_menu(void* window);
Image render(const Menu& menu, int client_height, const Motion* motion = nullptr);
Image render_hint(const std::vector<HintRow>& rows, const std::string& title, int client_width, int client_height);
struct KeyPrompt {
    std::string label;
    int mouse = -1;
};

Image render_key_prompt(const KeyPrompt& prompt, int width, int height);
Image render_titlebar(int width, int height, const std::string& title, int hover, int pressed, bool maximized, bool focused);

}
