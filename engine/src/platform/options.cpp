#include "wp/options.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <utility>

#include "wp/settings.h"
#include "wp/ui_text.h"

namespace wp::options {

namespace {

constexpr const char* kLiveKeys[] = {
    "video.scale",         "video.fullscreen",    "video.copy_filter",   "input.gamepads", "input.auto_grip",
    "input.real_wiimote_mouse", "input.wake_on_mouse", "input.hide_cursor",   "input.controls_hint", "input.button_prompts", "system.skip_notices", "system.discord_presence", "system.options_menu", "audio.mute", "audio.wiimote_speaker", "saves.backups", "system.interface_language",
};

struct Language {
    const char* code;
    const char* name;
};

constexpr Language kLanguages[] = {{"auto", nullptr}, {"en", "English"},  {"de", "Deutsch"},   {"fr", "Français"},
                                   {"es", "Español"}, {"it", "Italiano"}, {"nl", "Nederlands"}};

constexpr int kMaxScale = 6;

constexpr const char* kBackupCounts[] = {"0", "1", "3", "5", "10", "20"};

bool known(const std::string& key) {
    std::vector<std::string> all = settings::keys();
    return std::find(all.begin(), all.end(), key) != all.end();
}

bool enabled_text(const std::string& value) {
    return !(value == "0" || value == "false" || value == "off" || value == "no");
}

std::mutex g_overlay_mutex;
Image g_overlay;
bool g_overlay_visible = false;
bool g_overlay_modal = false;
uint64_t g_overlay_version = 0;
float g_overlay_from = 0.0f;
int64_t g_overlay_changed = 0;

constexpr float kOpenMs = 170.0f;
constexpr float kCloseMs = 120.0f;
constexpr float kDim = 0.52f;
constexpr float kRise = 0.03f;
constexpr size_t kPageCount = 4;

int64_t clock_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

float progress_locked(int64_t now) {
    return transition(g_overlay_from, g_overlay_visible, now - g_overlay_changed);
}

const char* page_label(const std::string& key) {
    if (key.rfind("video.", 0) == 0) {
        return "menu.video";
    }
    if (key.rfind("input.", 0) == 0) {
        return "menu.controls";
    }
    if (key.rfind("system.", 0) == 0) {
        return "menu.system";
    }
    return "menu.audio";
}

}

bool live(const std::string& key) {
    for (const char* entry : kLiveKeys) {
        if (key == entry) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> choices(const std::string& key) {
    if (key == "video.scale") {
        std::vector<std::string> scales;
        for (int scale = 1; scale <= kMaxScale; scale++) {
            scales.push_back(std::to_string(scale));
        }
        return scales;
    }
    if (key == "video.gpu") {
        return {"auto", "power_saving"};
    }
    if (key == "system.interface_language") {
        return {"en", "es", "gl", "tr"};
    }
    if (key == "system.language") {
        std::vector<std::string> codes;
        for (const Language& language : kLanguages) {
            codes.push_back(language.code);
        }
        return codes;
    }
    if (key == "saves.backups") {
        return std::vector<std::string>(std::begin(kBackupCounts), std::end(kBackupCounts));
    }
    if (known(key)) {
        return {"0", "1"};
    }
    return {};
}

std::string shown_value(const std::string& key, const std::string& value) {
    const ui::Text& text = ui::text();
    if (key == "video.scale") {
        return value == "1" ? text.menu_native : value + "x";
    }
    if (key == "video.gpu") {
        std::string label = "video.gpu." + value;
        const char* shown = ui::label(label.c_str());
        return label == shown ? value : shown;
    }
    if (key == "system.interface_language") {
        return value == "es" ? "Español" : value == "gl" ? "Galego" : value == "tr" ? "Türkçe" : "English";
    }
    if (key == "system.language") {
        for (const Language& language : kLanguages) {
            if (value == language.code) {
                return language.name ? language.name : text.menu_system;
            }
        }
        return value;
    }
    if (key == "saves.backups") {
        return value == "0" ? text.menu_off : value;
    }
    return enabled_text(value) ? text.menu_on : text.menu_off;
}

std::string step_value(const std::string& key, const std::string& value, int step) {
    std::vector<std::string> list = choices(key);
    if (list.empty()) {
        return value;
    }
    auto found = std::find(list.begin(), list.end(), value);
    int index = 0;
    if (found != list.end()) {
        index = static_cast<int>(found - list.begin());
    } else if (list.size() == 2 && list[0] == "0" && list[1] == "1") {
        index = enabled_text(value) ? 1 : 0;
    } else if (key == "saves.backups") {
        int current = std::atoi(value.c_str());
        index = 0;
        while (index + 1 < static_cast<int>(list.size()) && std::atoi(list[static_cast<size_t>(index) + 1].c_str()) <= current) {
            index++;
        }
    } else {
        return list.front();
    }
    int count = static_cast<int>(list.size());
    index = ((index + step) % count + count) % count;
    return list[static_cast<size_t>(index)];
}

std::vector<Page> pages() {
    std::vector<Page> result;
    std::vector<std::string> all = settings::keys();
    for (size_t i = 0; i < all.size(); i++) {
        const char* label = page_label(all[i]);
        if (result.empty() || std::strcmp(result.back().label, label) != 0) {
            result.push_back({label, i, 0});
        }
        result.back().count++;
    }
    return result;
}

size_t Menu::page() const {
    std::vector<Page> list = pages();
    for (size_t i = 0; i < list.size(); i++) {
        if (selection_ < list[i].first + list[i].count) {
            return i;
        }
    }
    return 0;
}

void Menu::set_open(bool open) {
    open_ = open;
    hover_ = Hover{};
}

bool Menu::set_hover(const Hover& hover) {
    if (hover_ == hover) {
        return false;
    }
    hover_ = hover;
    return true;
}

void Menu::select(size_t index) {
    size_t count = settings::keys().size();
    if (index < count) {
        selection_ = index;
    }
}

std::vector<Row> Menu::rows() const {
    std::vector<Row> result;
    for (const std::string& key : settings::keys()) {
        Row row;
        row.key = key;
        row.label = ui::label(key.c_str());
        row.value = shown_value(key, settings::text(key.c_str(), nullptr));
        row.live = live(key);
        std::vector<std::string> options = choices(key);
        row.toggle = options.size() == 2 && options[0] == "0" && options[1] == "1";
        row.on = row.toggle && enabled_text(settings::text(key.c_str(), nullptr));
        result.push_back(row);
    }
    return result;
}

std::string Menu::handle(Action action) {
    std::vector<std::string> all = settings::keys();
    if (all.empty()) {
        return "";
    }
    size_t count = all.size();
    selection_ = std::min(selection_, count - 1);
    switch (action) {
    case Action::Up:
        selection_ = (selection_ + count - 1) % count;
        return "";
    case Action::Down:
        selection_ = (selection_ + 1) % count;
        return "";
    case Action::Close:
        open_ = false;
        return "";
    case Action::PreviousPage:
    case Action::NextPage: {
        std::vector<Page> list = pages();
        size_t step = action == Action::NextPage ? 1 : list.size() - 1;
        selection_ = list[(page() + step) % list.size()].first;
        return "";
    }
    case Action::Previous:
    case Action::Next: {
        const std::string& key = all[selection_];
        std::string current = settings::text(key.c_str(), nullptr);
        std::string next = step_value(key, current, action == Action::Next ? 1 : -1);
        if (next == current) {
            return "";
        }
        settings::store(key.c_str(), next);
        return key;
    }
    }
    return "";
}

const Motion& Animator::update(const Menu& menu, int64_t now) {
    std::vector<Row> rows = menu.rows();
    std::vector<Page> list = pages();
    size_t page = menu.page();
    float row = list.empty() ? 0.0f : static_cast<float>(menu.selection() - list[page].first);
    if (!started_ || motion_.knobs.size() != rows.size()) {
        motion_ = Motion{};
        motion_.row = row;
        motion_.page = static_cast<float>(page);
        for (const Row& entry : rows) {
            motion_.knobs.push_back(entry.on ? 1.0f : 0.0f);
        }
        started_ = true;
        moving_ = false;
        page_ = page;
        last_ = now;
        return motion_;
    }
    float elapsed = moving_ ? std::clamp(static_cast<float>(now - last_), 0.0f, 50.0f) : 16.0f;
    last_ = now;
    moving_ = false;
    if (page != page_) {
        page_ = page;
        motion_.entrance = 0.0f;
        motion_.row = row;
    }
    auto approach = [&](float& value, float target, float rate) {
        value += (target - value) * (1.0f - std::exp(-rate * elapsed / 1000.0f));
        if (std::fabs(target - value) < 0.005f) {
            value = target;
        } else {
            moving_ = true;
        }
    };
    approach(motion_.row, row, 28.0f);
    approach(motion_.page, static_cast<float>(page), 26.0f);
    approach(motion_.entrance, 1.0f, 20.0f);
    for (size_t i = 0; i < rows.size(); i++) {
        approach(motion_.knobs[i], rows[i].on ? 1.0f : 0.0f, 24.0f);
    }
    return motion_;
}

uint32_t Repeat::update(uint32_t held, int64_t now) {
    uint32_t pressed = held & ~previous_;
    uint32_t fired = pressed;
    uint32_t repeating = held & previous_ & repeating_;
    if (pressed & repeating_) {
        next_ = now + delay_;
    } else if (repeating && now >= next_) {
        fired |= repeating;
        next_ = now + interval_;
    }
    previous_ = held;
    return fired;
}

Layout layout(int client_height, size_t rows) {
    Layout result;
    result.unit = std::clamp(client_height / 40, 14, 40);
    int unit = result.unit;
    result.padding = unit + unit / 4;
    result.title_height = unit * 3;
    result.row_height = unit * 9 / 4;
    result.footer_height = unit * 5 / 2;
    result.rail_width = unit * 11;
    result.rows = rows;
    result.width = unit * 44;
    result.height = result.padding * 2 + result.title_height + static_cast<int>(rows) * result.row_height + result.footer_height;
    return result;
}

Rect place(int client_width, int client_height, int width, int height) {
    Rect result;
    if (client_width <= 0 || client_height <= 0 || width <= 0 || height <= 0) {
        return result;
    }
    double scale = std::min({1.0, static_cast<double>(client_width) / width, static_cast<double>(client_height) / height});
    result.width = std::max(1, static_cast<int>(width * scale));
    result.height = std::max(1, static_cast<int>(height * scale));
    result.x = (client_width - result.width) / 2;
    result.y = (client_height - result.height) / 2;
    return result;
}

int row_at(const Layout& layout, const Rect& placed, int x, int y) {
    if (placed.width <= 0 || placed.height <= 0 || layout.row_height <= 0) {
        return -1;
    }
    int64_t bx = static_cast<int64_t>(x - placed.x) * layout.width / placed.width;
    int64_t by = static_cast<int64_t>(y - placed.y) * layout.height / placed.height;
    int64_t top = layout.padding + layout.title_height;
    if (x < placed.x || y < placed.y || bx < layout.padding + layout.rail_width || bx >= layout.width - layout.padding || by < top) {
        return -1;
    }
    int64_t index = (by - top) / layout.row_height;
    return index < static_cast<int64_t>(layout.rows) ? static_cast<int>(index) : -1;
}

Rect control_rect(const Layout& layout, size_t row) {
    Rect result;
    int unit = layout.unit;
    int rows_top = layout.padding + layout.title_height;
    result.width = unit * 10;
    result.height = unit * 8 / 5;
    result.x = layout.width - layout.padding - unit / 2 - result.width;
    result.y = rows_top + static_cast<int>(row) * layout.row_height + (layout.row_height - result.height) / 2;
    return result;
}

Rect close_rect(const Layout& layout) {
    Rect result;
    int unit = layout.unit;
    result.width = unit * 2;
    result.height = unit * 2;
    result.x = layout.width - layout.padding - result.width;
    result.y = layout.padding + (layout.title_height - unit / 2 - result.height) / 2;
    return result;
}

Rect tab_rect(const Layout& layout, size_t tab) {
    Rect result;
    result.x = layout.padding / 2;
    result.y = layout.padding + layout.title_height + static_cast<int>(tab) * layout.row_height;
    result.width = layout.rail_width - layout.unit / 2;
    result.height = layout.row_height;
    return result;
}

Hover hit_test(const Layout& layout, const Rect& placed, int x, int y) {
    Hover result;
    if (placed.width <= 0 || placed.height <= 0 || x < placed.x || y < placed.y || x >= placed.x + placed.width || y >= placed.y + placed.height) {
        return result;
    }
    int64_t bx = static_cast<int64_t>(x - placed.x) * layout.width / placed.width;
    int64_t by = static_cast<int64_t>(y - placed.y) * layout.height / placed.height;
    Rect close = close_rect(layout);
    int margin = layout.unit / 2;
    if (bx >= close.x - margin && bx < close.x + close.width + margin && by >= close.y - margin && by < close.y + close.height + margin) {
        result.part = Part::Close;
        return result;
    }
    for (size_t i = 0; i < kPageCount; i++) {
        Rect tab = tab_rect(layout, i);
        if (bx >= tab.x && bx < tab.x + tab.width && by >= tab.y && by < tab.y + tab.height) {
            result.row = static_cast<int>(i);
            result.part = Part::Tab;
            return result;
        }
    }
    int row = row_at(layout, placed, x, y);
    if (row < 0) {
        return result;
    }
    result.row = row;
    result.part = Part::Label;
    Rect control = control_rect(layout, static_cast<size_t>(row));
    int top = layout.padding + layout.title_height + row * layout.row_height;
    if (bx >= control.x - margin && bx < control.x + control.width + margin && by >= top && by < top + layout.row_height) {
        int arrow = layout.unit * 2;
        result.part = bx < control.x + arrow ? Part::Previous : bx >= control.x + control.width - arrow ? Part::Next : Part::Value;
    }
    return result;
}

std::vector<HintRow> hint_rows(const keymap::Bindings& bindings, ui::Language language) {
    using keymap::Action;
    std::vector<HintRow> rows;
    rows.push_back({ui::label("hint.pointer", language), ui::label("hint.mouse", language), ""});
    auto add = [&](const std::string& name, const std::string& keys, const char* icon = "") {
        if (!keys.empty()) {
            rows.push_back({name, keys, icon});
        }
    };
    auto keys_of = [&](Action action) { return keymap::format(bindings.of(action), "/"); };
    auto joined = [&](std::initializer_list<Action> actions) {
        std::string result;
        for (Action action : actions) {
            std::string keys = keys_of(action);
            if (!keys.empty()) {
                result += result.empty() ? "" : "  ";
                result += keys;
            }
        }
        return result;
    };
    add("A", keys_of(Action::A), "a");
    add("B", keys_of(Action::B), "b");
    add("1", keys_of(Action::One), "one");
    add("2", keys_of(Action::Two), "two");
    add("+", keys_of(Action::Plus), "plus");
    add("-", keys_of(Action::Minus), "minus");
    add(ui::label("hint.dpad", language), joined({Action::Up, Action::Down, Action::Left, Action::Right}), "dpad");
    add(ui::label("hint.shake", language), keys_of(Action::Shake));
    add(ui::label("hint.swing", language), joined({Action::SwingUp, Action::SwingDown}));
    add(ui::label("hint.tilt", language), joined({Action::TiltLeft, Action::TiltRight, Action::TiltUp, Action::TiltDown}));
    add(ui::label("hint.mouse_motion", language), keys_of(Action::MouseMotion));
    return rows;
}

bool InstructionWatch::update(const std::vector<std::string>& modules, const char* instruction, const char* minigame_prefix) {
    size_t prefix_size = minigame_prefix ? std::strlen(minigame_prefix) : 0;
    bool instruction_loaded = false;
    bool minigame_loaded = false;
    bool other_loaded = false;
    for (const std::string& name : modules) {
        if (instruction && name == instruction) {
            instruction_loaded = true;
        } else if (prefix_size > 0 && name.compare(0, prefix_size, minigame_prefix) == 0) {
            minigame_loaded = true;
        } else {
            other_loaded = true;
        }
    }
    if (minigame_loaded) {
        after_minigame_ = true;
    } else if (other_loaded) {
        after_minigame_ = false;
    }
    return instruction_loaded && !after_minigame_;
}

float transition(float from, bool visible, int64_t elapsed_ms) {
    float step = static_cast<float>(std::max<int64_t>(elapsed_ms, 0)) / (visible ? kOpenMs : kCloseMs);
    return std::clamp(visible ? from + step : from - step, 0.0f, 1.0f);
}

Presentation presentation(bool modal, float progress) {
    float rest = 1.0f - std::clamp(progress, 0.0f, 1.0f);
    Presentation result;
    result.opacity = 1.0f - rest * rest * rest;
    if (modal) {
        result.dim = result.opacity * kDim;
        result.rise = (1.0f - result.opacity) * kRise;
    }
    return result;
}

Presentation current_presentation() {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    return presentation(g_overlay_modal, progress_locked(clock_ms()));
}

void show_overlay(Image image, bool modal) {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    if (!g_overlay_visible || g_overlay_modal != modal) {
        int64_t now = clock_ms();
        g_overlay_from = g_overlay_modal == modal ? progress_locked(now) : 0.0f;
        g_overlay_changed = now;
    }
    g_overlay = std::move(image);
    g_overlay_visible = true;
    g_overlay_modal = modal;
    g_overlay_version++;
}

void hide_overlay() {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    if (!g_overlay_visible) {
        return;
    }
    int64_t now = clock_ms();
    g_overlay_from = progress_locked(now);
    g_overlay_changed = now;
    g_overlay_visible = false;
    g_overlay_version++;
}

bool take_overlay(uint64_t& version, Image& image, bool& visible) {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    if (version == g_overlay_version) {
        return false;
    }
    version = g_overlay_version;
    visible = g_overlay_visible;
    image = std::move(g_overlay);
    g_overlay = Image{};
    return true;
}

}
