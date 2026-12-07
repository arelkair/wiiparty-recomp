#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "wp/keymap.h"
#include "wp/ui_text.h"

namespace wp::options {

enum class Action { Up, Down, Previous, Next, Close, PreviousPage, NextPage };

struct Page {
    const char* label = "";
    size_t first = 0;
    size_t count = 0;
};

std::vector<Page> pages();

struct HintRow {
    std::string name;
    std::string keys;
    std::string icon;
};

std::vector<HintRow> hint_rows(const keymap::Bindings& bindings, ui::Language language);

class InstructionWatch {
public:
    bool update(const std::vector<std::string>& modules, const char* instruction, const char* minigame_prefix);

private:
    bool after_minigame_ = false;
};

enum class Part { None, Label, Previous, Value, Next, Close, Tab };

struct Hover {
    int row = -1;
    Part part = Part::None;

    bool operator==(const Hover& other) const { return row == other.row && part == other.part; }
    bool operator!=(const Hover& other) const { return !(*this == other); }
};

struct Row {
    std::string key;
    std::string label;
    std::string value;
    bool live = false;
    bool toggle = false;
    bool on = false;
};

bool live(const std::string& key);
std::vector<std::string> choices(const std::string& key);
std::string shown_value(const std::string& key, const std::string& value);
std::string step_value(const std::string& key, const std::string& value, int step);

class Menu {
public:
    bool open() const { return open_; }
    void set_open(bool open);
    size_t selection() const { return selection_; }
    void select(size_t index);
    size_t page() const;
    std::vector<Row> rows() const;
    std::string handle(Action action);
    const Hover& hover() const { return hover_; }
    bool set_hover(const Hover& hover);

private:
    bool open_ = false;
    size_t selection_ = 0;
    Hover hover_;
};

struct Motion {
    float row = 0.0f;
    float page = 0.0f;
    float entrance = 1.0f;
    std::vector<float> knobs;
};

class Animator {
public:
    const Motion& update(const Menu& menu, int64_t now);
    bool moving() const { return moving_; }
    void reset() { started_ = false; moving_ = false; }

private:
    Motion motion_;
    size_t page_ = 0;
    int64_t last_ = 0;
    bool started_ = false;
    bool moving_ = false;
};

class Repeat {
public:
    Repeat(uint32_t repeating, int64_t delay, int64_t interval) : repeating_(repeating), delay_(delay), interval_(interval) {}
    uint32_t update(uint32_t held, int64_t now);

private:
    uint32_t repeating_;
    int64_t delay_;
    int64_t interval_;
    uint32_t previous_ = 0;
    int64_t next_ = 0;
};

struct Layout {
    int unit = 0;
    int width = 0;
    int height = 0;
    int padding = 0;
    int title_height = 0;
    int row_height = 0;
    int footer_height = 0;
    int rail_width = 0;
    size_t rows = 0;
};

struct Rect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

Layout layout(int client_height, size_t rows);
Rect place(int client_width, int client_height, int width, int height);
int row_at(const Layout& layout, const Rect& placed, int x, int y);
Rect control_rect(const Layout& layout, size_t row);
Rect close_rect(const Layout& layout);
Rect tab_rect(const Layout& layout, size_t tab);
Hover hit_test(const Layout& layout, const Rect& placed, int x, int y);

struct Image {
    std::vector<uint32_t> pixels;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct Presentation {
    float opacity = 0.0f;
    float dim = 0.0f;
    float rise = 0.0f;
};

float transition(float from, bool visible, int64_t elapsed_ms);
Presentation presentation(bool modal, float progress);
Presentation current_presentation();

void show_overlay(Image image, bool modal = false);
void hide_overlay();
bool take_overlay(uint64_t& version, Image& image, bool& visible);

}
