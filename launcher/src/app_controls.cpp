#include "app.h"
#include "embedded.h"

#include <algorithm>
#include <cmath>

#include "keys.h"
#include "layout.h"
#include "texts.h"
#include "wp/input.h"
#include "wp/keymap.h"
#include "wp/padmap.h"
#include "wp/ui_text.h"

namespace {

constexpr float kStickThreshold = 0.5f;
constexpr float kTriggerThreshold = 0.5f;

enum class PadStyle { Xbox, Nintendo, PlayStation };

PadStyle pad_style() {
    int count = 0;
    SDL_JoystickID* ids = gamepads(count);
    PadStyle style = PadStyle::Xbox;
    if (count > 0) {
        switch (SDL_GetGamepadTypeForID(ids[0])) {
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
            style = PadStyle::Nintendo;
            break;
        case SDL_GAMEPAD_TYPE_PS3:
        case SDL_GAMEPAD_TYPE_PS4:
        case SDL_GAMEPAD_TYPE_PS5:
            style = PadStyle::PlayStation;
            break;
        default:
            break;
        }
    }
    SDL_free(ids);
    return style;
}

std::string face_name(int physical, PadStyle style) {
    static const char* xbox[] = {"A", "B", "X", "Y"};
    static const char* nintendo[] = {"B", "A", "Y", "X"};
    static const char* playstation[] = {"pad.cross", "pad.circle", "pad.square", "pad.triangle"};
    if (style == PadStyle::PlayStation) {
        return wp::ui::label(playstation[physical]);
    }
    return style == PadStyle::Nintendo ? nintendo[physical] : xbox[physical];
}

std::string physical_label(int physical, PadStyle style) {
    const Texts& t = texts();
    const char* labels[] = {t.pad_south,      t.pad_east,          t.pad_west,           t.pad_north,    t.pad_back,      t.pad_guide,
                            t.pad_start,      t.pad_left_stick,    t.pad_right_stick,    t.pad_left_shoulder, t.pad_right_shoulder,
                            t.pad_dpad_up,    t.pad_dpad_down,     t.pad_dpad_left,      t.pad_dpad_right,    t.pad_left_trigger, t.pad_right_trigger};
    if (physical > wp::padmap::kRightTrigger && physical < wp::padmap::kPhysicalCount) {
        std::string key = std::string("pad.") + wp::padmap::physical_name(physical);
        return wp::ui::label(key.c_str());
    }
    if (physical >= wp::padmap::kSouth && physical <= wp::padmap::kNorth) {
        return face_name(physical, style) + " – " + labels[physical];
    }
    return physical >= 0 && physical <= wp::padmap::kRightTrigger ? labels[physical] : t.pad_auto;
}

const char* wii_button_label(size_t action) {
    const char* labels[] = {"A", "B", "1", "2", "+", "−", "HOME"};
    if (action < wp::padmap::kButtonActionCount) {
        return labels[action];
    }
    return action < wp::padmap::kActionCount ? action_name(wp::padmap::action_name(action)) : "";
}

std::string held_names(uint32_t buttons) {
    std::string text;
    auto add = [&](const char* name) {
        if (!text.empty()) {
            text += "  ·  ";
        }
        text += name;
    };
    for (size_t i = 0; i < wp::keymap::kActionCount; i++) {
        const wp::keymap::ActionInfo& info = wp::keymap::action(i);
        if (info.buttons != 0 && (buttons & info.buttons) == info.buttons) {
            add(action_name(info.name));
        }
    }
    return text;
}

std::string shown_keys(const std::string& value) {
    std::string text = wp::keymap::format(wp::keymap::parse(value).codes, ", ");
    return text.empty() ? texts().keys_none : text;
}

struct Slot {
    const char* action;
    const char* part;
};

std::string compact_keys(const std::string& value) {
    static const struct {
        const char* name;
        const char* shown;
    } names[] = {{"Up", "↑"},        {"Down", "↓"},       {"Left", "←"},        {"Right", "→"},          {"MouseLeft", "LMB"},   {"MouseRight", "RMB"},
                 {"MouseMiddle", "MMB"}, {"WheelUp", "Wheel ↑"}, {"WheelDown", "Wheel ↓"}, {"Backspace", "Bksp"}, {"Plus", "+"},         {"Minus", "−"},
                 {"NumPlus", "Num +"},   {"NumMinus", "Num −"}};
    std::string text;
    for (int code : wp::keymap::parse(value).codes) {
        std::string name = wp::keymap::key_name(code);
        for (const auto& entry : names) {
            if (name == entry.name) {
                name = entry.shown;
                break;
            }
        }
        text += (text.empty() ? "" : ", ") + name;
    }
    return text.empty() ? std::string(texts().keys_none) : text;
}

constexpr const char* kPhysicalParts[] = {"south", "east",      "west",      "north",     "back",      "guide",     "start",   "stick_l", "stick_r", "l",      "r",
                                          "dpad_up", "dpad_down", "dpad_left", "dpad_right", "zl",       "zr",        "stick_r", "stick_r", "stick_r", "stick_r",
                                          "stick_l", "stick_l", "stick_l", "stick_l"};
static_assert(sizeof(kPhysicalParts) / sizeof(kPhysicalParts[0]) == wp::padmap::kPhysicalCount);

const char* default_part(const std::string& action, bool nintendo) {
    static const Slot parts[] = {{"one", "west"},      {"two", "north"},          {"plus", "start"},       {"minus", "back"},
                                 {"home", "guide"},    {"shake", "zl"},           {"swing_up", "dpad_up"}, {"swing_down", "dpad_down"},
                                 {"up", "dpad_up"},    {"down", "dpad_down"},     {"left", "dpad_left"},   {"right", "dpad_right"},
                                 {"tilt_left", "stick_r"},  {"tilt_right", "stick_r"}, {"tilt_up", "stick_r"},
                                 {"tilt_down", "stick_r"}};
    if (action == "a") {
        return nintendo ? "east" : "south";
    }
    if (action == "b") {
        return nintendo ? "south" : "east";
    }
    for (const Slot& slot : parts) {
        if (action == slot.action) {
            return slot.part;
        }
    }
    return "";
}

int keymap_index(const std::string& name) {
    for (size_t i = 0; i < wp::keymap::kActionCount; i++) {
        if (name == wp::keymap::action(i).name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int padmap_index(const std::string& name) {
    for (size_t i = 0; i < wp::padmap::kActionCount; i++) {
        if (name == wp::padmap::action_name(i)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

const char* left_shoulder_name(PadStyle style) {
    return style == PadStyle::PlayStation ? "L1" : style == PadStyle::Nintendo ? "L" : "LB";
}

std::string compact_physical(int physical, PadStyle style) {
    using namespace wp::padmap;
    const bool nintendo = style == PadStyle::Nintendo;
    const bool playstation = style == PadStyle::PlayStation;
    const std::string pad = texts().bindings_dpad;
    switch (physical) {
    case kSouth:
    case kEast:
    case kWest:
    case kNorth:
        return face_name(physical, style);
    case kBack:
        return nintendo ? "−" : playstation ? "Share" : "View";
    case kGuide:
        return nintendo ? "HOME" : playstation ? "PS" : "Guide";
    case kStart:
        return nintendo ? "+" : playstation ? "Options" : "Menu";
    case kLeftStick:
        return playstation ? "L3" : "LS";
    case kRightStick:
        return playstation ? "R3" : "RS";
    case kLeftShoulder:
        return left_shoulder_name(style);
    case kRightShoulder:
        return playstation ? "R1" : nintendo ? "R" : "RB";
    case kLeftTrigger:
        return playstation ? "L2" : nintendo ? "ZL" : "LT";
    case kRightTrigger:
        return playstation ? "R2" : nintendo ? "ZR" : "RT";
    case kDpadUp:
        return pad + " ↑";
    case kDpadDown:
        return pad + " ↓";
    case kDpadLeft:
        return pad + " ←";
    case kDpadRight:
        return pad + " →";
    case kRightStickUp:
        return "RS ↑";
    case kRightStickDown:
        return "RS ↓";
    case kRightStickLeft:
        return "RS ←";
    case kRightStickRight:
        return "RS →";
    case kLeftStickUp:
        return "LS ↑";
    case kLeftStickDown:
        return "LS ↓";
    case kLeftStickLeft:
        return "LS ←";
    case kLeftStickRight:
        return "LS →";
    default:
        return texts().pad_auto;
    }
}

int default_physical(const char* part) {
    for (int i = 0; i < wp::padmap::kPhysicalCount; i++) {
        if (std::string(part) == kPhysicalParts[i]) {
            return i;
        }
    }
    return wp::padmap::kAutomatic;
}

int default_direction(const std::string& action) {
    static const struct {
        const char* action;
        int physical;
    } directions[] = {{"swing_up", wp::padmap::kDpadUp},         {"swing_down", wp::padmap::kDpadDown},   {"tilt_left", wp::padmap::kRightStickLeft},
                      {"tilt_right", wp::padmap::kRightStickRight}, {"tilt_up", wp::padmap::kRightStickUp}, {"tilt_down", wp::padmap::kRightStickDown}};
    for (const auto& direction : directions) {
        if (action == direction.action) {
            return direction.physical;
        }
    }
    return wp::padmap::kAutomatic;
}

bool small_link(const char* id, const char* label, ImVec2 right) {
    const ui::Palette& p = ui::palette();
    ImVec2 size = ui::text_size(label, Font::Regular, ui::size::kSmall);
    ImVec2 at(right.x - size.x, right.y);
    ImGui::SetCursorScreenPos(at);
    bool pressed = ImGui::InvisibleButton(id, size);
    ui::push_font(Font::Regular, ui::size::kSmall);
    ImGui::GetWindowDrawList()->AddText(at, ImGui::IsItemHovered() ? p.accent : p.secondary, label);
    ui::pop_font();
    return pressed;
}

}

void App::track_held(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        int code = wp::keymap::key_code(key_event_name(event.key));
        if (code != 0) {
            if (event.type == SDL_EVENT_KEY_DOWN) {
                held_codes_.insert(code);
            } else {
                held_codes_.erase(code);
            }
        }
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        int code = wp::keymap::key_code(mouse_button_name(event.button.button));
        if (code != 0) {
            if (event.type != SDL_EVENT_MOUSE_BUTTON_DOWN) {
                held_codes_.erase(code);
            } else if (!ImGui::IsAnyItemHovered()) {
                held_codes_.insert(code);
            }
        }
        break;
    }
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        held_codes_.clear();
        break;
    case SDL_EVENT_GAMEPAD_REMOVED: {
        auto found = tester_pads_.find(event.gdevice.which);
        if (found != tester_pads_.end()) {
            if (found->second) {
                SDL_CloseGamepad(found->second);
            }
            tester_pads_.erase(found);
        }
        break;
    }
    default:
        break;
    }
}

uint32_t App::keyboard_buttons() {
    uint32_t buttons = 0;
    for (size_t i = 0; i < wp::keymap::kActionCount; i++) {
        for (int code : wp::keymap::parse(value(wp::keymap::setting_key(i))).codes) {
            if (held_codes_.count(code)) {
                buttons |= wp::keymap::action(i).buttons;
            }
        }
    }
    return buttons;
}

uint32_t App::gamepad_buttons(SDL_Gamepad* pad) {
    wp::padmap::Pressed pressed;
    pressed.nintendo_layout = SDL_GetGamepadButtonLabel(pad, SDL_GAMEPAD_BUTTON_SOUTH) == SDL_GAMEPAD_BUTTON_LABEL_B;
    for (int i = 0; i < wp::padmap::kLeftTrigger; i++) {
        pressed.held[i] = SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(i));
    }
    pressed.held[wp::padmap::kLeftTrigger] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 32767.0f > kTriggerThreshold;
    pressed.held[wp::padmap::kRightTrigger] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 32767.0f > kTriggerThreshold;
    float right_x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX) / 32767.0f;
    float right_y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY) / 32767.0f;
    pressed.held[wp::padmap::kRightStickUp] = right_y < -kStickThreshold;
    pressed.held[wp::padmap::kRightStickDown] = right_y > kStickThreshold;
    pressed.held[wp::padmap::kRightStickLeft] = right_x < -kStickThreshold;
    pressed.held[wp::padmap::kRightStickRight] = right_x > kStickThreshold;
    float left_x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
    float left_y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
    pressed.held[wp::padmap::kLeftStickUp] = left_y < -kStickThreshold;
    pressed.held[wp::padmap::kLeftStickDown] = left_y > kStickThreshold;
    pressed.held[wp::padmap::kLeftStickLeft] = left_x < -kStickThreshold;
    pressed.held[wp::padmap::kLeftStickRight] = left_x > kStickThreshold;
    wp::padmap::Mapping mapping{};
    for (size_t i = 0; i < wp::padmap::kActionCount; i++) {
        mapping[i] = wp::padmap::physical_from_name(value(wp::padmap::setting_key(i)));
    }
    return wp::padmap::buttons(pressed, false, mapping);
}

void App::tester_section(float width) {
    const ui::Palette& p = ui::palette();
    const Texts& t = texts();
    ui::text(t.tester_title, Font::Semibold, ui::size::kDetail, p.secondary);
    ui::gap(10);
    Card card(width);
    int count = 0;
    SDL_JoystickID* ids = gamepads(count);
    for (int player = 0; player < 4; player++) {
        SDL_Gamepad* pad = nullptr;
        if (player < count) {
            auto found = tester_pads_.find(ids[player]);
            pad = found != tester_pads_.end() ? found->second : SDL_OpenGamepad(ids[player]);
            tester_pads_[ids[player]] = pad;
        }
        if (player > 0 && !pad) {
            break;
        }
        std::string source;
        uint32_t buttons = 0;
        if (player == 0) {
            source = t.tester_keyboard;
            buttons |= keyboard_buttons();
        }
        if (pad) {
            const char* name = SDL_GetGamepadName(pad);
            source += (source.empty() ? "" : " + ") + std::string(name ? name : "?");
            buttons |= gamepad_buttons(pad);
        }
        if (player > 0) {
            inset_separator(width);
        }
        std::string label = format(t.tester_player, std::to_string(player + 1)) + "  ·  " + source;
        std::string held = held_names(buttons);
        ImGui::PushID(player);
        row(width, label.c_str(), held.empty() ? t.tester_idle : held.c_str(), 0.0f, 0.0f, [] {});
        ImGui::PopID();
    }
    SDL_free(ids);
    card.end();
    ui::gap(28);
}

void App::reset_bindings() {
    stop_capture();
    if (bindings_device_ == 1) {
        for (size_t i = 0; i < wp::keymap::kActionCount; i++) {
            store(wp::keymap::setting_key(i), wp::keymap::action(i).defaults);
        }
        return;
    }
    for (size_t i = 0; i < wp::padmap::kActionCount; i++) {
        store(wp::padmap::setting_key(i), wp::padmap::physical_name(wp::padmap::kAutomatic));
    }
}

void App::key_binding_chip(size_t action, float width, bool compact) {
    const Texts& t = texts();
    bool capturing = capturing_ == static_cast<int>(action);
    std::string shown = capturing ? (capture_reserved_ ? t.keys_reserved : t.keys_press)
                                  : compact ? compact_keys(value(wp::keymap::setting_key(action)))
                                            : shown_keys(value(wp::keymap::setting_key(action)));
    ImRect rect;
    if (ui::key_chip("chip", shown.c_str(), capturing, width, rect)) {
        capturing_ = static_cast<int>(action);
        capture_reserved_ = false;
    }
    if (capturing) {
        capture_rect_ = rect;
    }
}

void App::bindings_section(float width) {
    const ui::Palette& p = ui::palette();
    const Texts& t = texts();
    Card card(width);
    ImVec2 start = ImGui::GetCursorScreenPos();
    ImDrawList* list = ImGui::GetWindowDrawList();
    float inner = width - px(36);

    std::vector<const char*> devices = {t.bindings_gamepad, t.tester_keyboard};
    ImGui::SetCursorScreenPos(start + ImVec2(px(18), px(18)));
    if (ui::segmented("device", devices, bindings_device_)) {
        stop_capture();
    }
    float top = start.y + px(70);
    const bool keyboard = bindings_device_ == 1;

    SDL_Gamepad* pad = nullptr;
    int count = 0;
    SDL_JoystickID* ids = gamepads(count);
    if (count > 0) {
        auto found = tester_pads_.find(ids[0]);
        if (found == tester_pads_.end()) {
            found = tester_pads_.emplace(ids[0], SDL_OpenGamepad(ids[0])).first;
        }
        pad = found->second;
    }
    SDL_free(ids);
    PadStyle style = pad_style();
    const bool nintendo = style == PadStyle::Nintendo;
    uint32_t held = keyboard ? keyboard_buttons() : pad ? gamepad_buttons(pad) : 0;

    struct Group {
        const char* title;
        bool held_shoulder;
        std::vector<const char*> actions;
    };
    const std::vector<Group> left = {{t.bindings_dpad, false, {"up", "down", "left", "right"}},
                                     {t.bindings_more, false, {"minus", "home", "shake"}},
                                     {t.bindings_swing, true, {"swing_up", "swing_down"}}};
    const std::vector<Group> right = {{t.bindings_buttons, false, {"plus", "two", "one", "b", "a"}},
                                      {t.bindings_tilt, true, {"tilt_up", "tilt_down", "tilt_left", "tilt_right"}}};
    const float pitch = px(42);
    const float header = px(30);
    auto height = [&](const std::vector<Group>& groups) {
        float total = -px(6);
        for (const Group& group : groups) {
            total += header + pitch * static_cast<float>(group.actions.size());
        }
        return total;
    };

    const bool wide = width >= px(700);
    float column = wide ? std::clamp(inner * 0.3f, px(200), px(270)) : std::floor((inner - px(16)) * 0.5f);
    float draw_width = wide ? std::min(inner - column * 2 - px(32), px(440)) : std::min(inner, px(360));
    const char* svg_name = nintendo ? "pad_switchpro" : style == PadStyle::PlayStation ? "pad_dualsense" : "pad_xbox";
    // Parts are drawn from the controller SVGs in the Gamepad Asset Pack; the pressed ones are tinted.
    pad_svg_.build(SDL_GetRenderer(window_), blob(svg_name), draw_width, p.accent);
    float pad_height = pad_svg_.ready() ? pad_svg_.size().y : px(220);
    float rows = std::max(height(left), height(right));
    float body = wide ? std::max(rows, pad_height) : pad_height + px(20) + rows;
    ImVec2 origin(std::round(start.x + (width - draw_width) * 0.5f), std::round(wide ? top + (body - pad_height) * 0.5f : top));

    PadSvg::Pose pose;
    if (keyboard) {
        for (size_t i = 0; i < wp::keymap::kActionCount; i++) {
            const wp::keymap::ActionInfo& info = wp::keymap::action(i);
            if (info.buttons != 0 && (held & info.buttons) == info.buttons) {
                pose.lit[default_part(info.name, nintendo)] = 1.0f;
            }
        }
    } else if (pad) {
        auto down = [&](SDL_GamepadButton button) { return SDL_GetGamepadButton(pad, button) ? 1.0f : 0.0f; };
        auto axis = [&](SDL_GamepadAxis which) { return SDL_GetGamepadAxis(pad, which) / 32767.0f; };
        pose.lit = {{"south", down(SDL_GAMEPAD_BUTTON_SOUTH)},         {"east", down(SDL_GAMEPAD_BUTTON_EAST)},
                    {"west", down(SDL_GAMEPAD_BUTTON_WEST)},           {"north", down(SDL_GAMEPAD_BUTTON_NORTH)},
                    {"l", down(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)},     {"r", down(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)},
                    {"zl", axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER)},       {"zr", axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)},
                    {"dpad_up", down(SDL_GAMEPAD_BUTTON_DPAD_UP)},     {"dpad_down", down(SDL_GAMEPAD_BUTTON_DPAD_DOWN)},
                    {"dpad_left", down(SDL_GAMEPAD_BUTTON_DPAD_LEFT)}, {"dpad_right", down(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)},
                    {"stick_l", down(SDL_GAMEPAD_BUTTON_LEFT_STICK)},  {"stick_r", down(SDL_GAMEPAD_BUTTON_RIGHT_STICK)},
                    {"back", down(SDL_GAMEPAD_BUTTON_BACK)},           {"start", down(SDL_GAMEPAD_BUTTON_START)},
                    {"guide", down(SDL_GAMEPAD_BUTTON_GUIDE)},         {"misc1", down(SDL_GAMEPAD_BUTTON_MISC1)}};
        pose.stick_left = ImVec2(axis(SDL_GAMEPAD_AXIS_LEFTX), axis(SDL_GAMEPAD_AXIS_LEFTY));
        pose.stick_right = ImVec2(axis(SDL_GAMEPAD_AXIS_RIGHTX), axis(SDL_GAMEPAD_AXIS_RIGHTY));
    }
    pad_svg_.draw(list, origin, pose, draw_width * 0.025f);

    std::vector<std::string> labels = {t.pad_auto};
    for (int i = 0; i < wp::padmap::kPhysicalCount; i++) {
        labels.push_back(physical_label(i, style));
    }

    const char* general = keyboard ? t.controls_intro : t.pad_map_detail;
    const char* motion_help = wp::ui::label("pad.motion_help");
    const char* footer = general;
    const bool interactive = ImGui::IsWindowHovered() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup);

    auto row_title = [&](const std::string& action) -> std::string {
        const size_t pad_action = static_cast<size_t>(padmap_index(action));
        if (pad_action < wp::padmap::kButtonActionCount) {
            return wii_button_label(pad_action);
        }
        const size_t underscore = action.find('_');
        return action_name(underscore == std::string::npos ? action.c_str() : action.c_str() + underscore + 1);
    };
    float label_width = 0.0f;
    for (const std::vector<Group>* groups : {&left, &right}) {
        for (const Group& group : *groups) {
            for (const char* name : group.actions) {
                label_width = std::max(label_width, ui::text_size(row_title(name).c_str(), Font::Regular, ui::size::kDetail).x);
            }
        }
    }
    label_width += px(18);

    auto place = [&](const std::vector<Group>& groups, bool on_left) {
        float x = on_left ? start.x + px(18) : start.x + width - px(18) - column;
        float y = wide ? top + std::round((body - height(groups)) * 0.5f) : top + pad_height + px(20);
        for (const Group& group : groups) {
            ImGui::SetCursorScreenPos(ImVec2(x, y + px(5)));
            ui::text(group.title, Font::Semibold, ui::size::kDetail, p.text);
            if (group.held_shoulder && !keyboard) {
                std::string note = format(t.bindings_hold, left_shoulder_name(style));
                ImVec2 size = ui::text_size(note.c_str(), Font::Regular, ui::size::kSmall);
                ImGui::SetCursorScreenPos(ImVec2(x + column - size.x, y + px(7)));
                ui::text(note.c_str(), Font::Regular, ui::size::kSmall, p.tertiary);
            }
            y += header;
            for (const char* name : group.actions) {
                const std::string action = name;
                const size_t pad_action = static_cast<size_t>(padmap_index(action));
                const int key = keymap_index(action);
                const uint32_t bits = wp::padmap::action_button(pad_action);
                const bool pressed = (held & bits) == bits;
                const bool direction = pad_action >= wp::padmap::kDirectionStart;
                const bool motion = pad_action >= wp::padmap::kButtonActionCount && !direction;
                ImGui::PushID(name);
                ImRect row(ImVec2(x, y), ImVec2(x + column, y + px(36)));
                bool hovered = interactive && ImGui::IsMouseHoveringRect(row.Min, row.Max);
                float lit = ui::animate(ImGui::GetID("lit"), pressed ? 1.0f : 0.0f, 30.0f);
                float aim = ui::animate(ImGui::GetID("aim"), hovered || (keyboard && capturing_ == key) ? 1.0f : 0.0f, 22.0f);

                int index = keyboard ? wp::padmap::kAutomatic : wp::padmap::physical_from_name(value(wp::padmap::setting_key(pad_action)));
                const char* part = index >= 0 ? kPhysicalParts[index] : default_part(action, nintendo);

                ImVec2 anchor;
                if (wide && pad_svg_.anchor(part, anchor)) {
                    anchor = origin + anchor;
                    float from_y = y + px(18);
                    ImVec2 from(on_left ? row.Max.x + px(4) : row.Min.x - px(4), from_y);
                    ImVec2 elbow(on_left ? std::max(from.x + px(8), origin.x - px(4)) : std::min(from.x - px(8), origin.x + draw_width + px(4)), from_y);
                    float strength = std::max(lit, aim);
                    ImU32 color = ui::mix(ui::mix(ui::fade(p.secondary, 0.22f), p.text, aim), p.accent, lit);
                    float thickness = px(1.0f) + px(1.0f) * strength;
                    list->AddLine(from, elbow, color, thickness);
                    list->AddLine(elbow, anchor, color, thickness);
                    list->AddCircleFilled(anchor, px(2.0f) + px(2.0f) * strength, color);
                }

                const std::string title = row_title(action);
                float title_height = ui::text_size(title.c_str(), Font::Regular, ui::size::kDetail).y;
                float title_width = ui::text_size(title.c_str(), Font::Regular, ui::size::kDetail).x;
                ImGui::SetCursorScreenPos(ImVec2(x, std::round(y + (px(36) - title_height) * 0.5f)));
                ui::text(title.c_str(), Font::Regular, ui::size::kDetail, ui::mix(ui::mix(p.secondary, p.text, std::max(lit, aim)), p.accent, lit));
                if (index >= 0) {
                    list->AddCircleFilled(ImVec2(x + title_width + px(8), y + px(18)), px(3), p.accent);
                }

                const bool clearable = keyboard && (hovered || capturing_ == key) && !value(wp::keymap::setting_key(static_cast<size_t>(key))).empty();
                const float control_width = column - label_width - (clearable ? px(24) : 0.0f);
                ImVec2 control(x + label_width, y);
                ImGui::SetCursorScreenPos(control);
                if (keyboard) {
                    key_binding_chip(static_cast<size_t>(key), control_width / ui::scale(), true);
                    if (clearable) {
                        if (small_link("clear", "×", ImVec2(row.Max.x - px(4), y + px(10)))) {
                            stop_capture();
                            store(wp::keymap::setting_key(static_cast<size_t>(key)), "");
                        }
                    }
                } else {
                    int choice = index + 1;
                    int tilt = default_direction(action);
                    int effective = index >= 0 ? index : tilt >= 0 ? tilt : default_physical(default_part(action, nintendo));
                    std::string shown = index < 0 && direction ? std::string(t.bindings_dpad_value)
                                        : effective >= 0       ? compact_physical(effective, style)
                                                               : std::string(t.pad_auto);
                    if (ui::dropdown("pad", labels, choice, control_width / ui::scale(), shown.c_str())) {
                        store(wp::padmap::setting_key(pad_action), wp::padmap::physical_name(choice - 1));
                    }
                }
                if (lit > 0.01f) {
                    list->AddRect(control, control + ImVec2(control_width, px(36)), ui::fade(p.accent, lit), px(10), px(1.5f));
                }
                if (hovered) {
                    const char* detail = motion && !keyboard ? motion_help : action_detail(name);
                    if (detail && *detail) {
                        footer = detail;
                    }
                }
                ImGui::PopID();
                y += pitch;
            }
        }
    };
    place(left, true);
    place(right, false);

    float footer_top = top + body + px(18);
    list->AddRectFilled(ImVec2(start.x + px(18), footer_top), ImVec2(start.x + width - px(18), footer_top + std::max(1.0f, std::floor(ui::scale()))), p.separator);
    ImGui::SetCursorScreenPos(ImVec2(start.x + px(18), footer_top + px(14)));
    ui::text(footer, Font::Regular, ui::size::kDetail, p.secondary, inner);
    float footer_height = ui::text_size(general, Font::Regular, ui::size::kDetail, inner).y;
    if (!keyboard) {
        footer_height = std::max(footer_height, ui::text_size(motion_help, Font::Regular, ui::size::kDetail, inner).y);
    }
    float bottom = footer_top + px(14) + footer_height;
    if (!keyboard && !pad) {
        ImGui::SetCursorScreenPos(ImVec2(start.x + px(18), bottom + px(8)));
        ui::text(wp::ui::label("pad.view_none"), Font::Regular, ui::size::kDetail, p.secondary, inner);
        bottom = ImGui::GetCursorScreenPos().y;
    }
    ImGui::SetCursorScreenPos(ImVec2(start.x, bottom + px(16)));
    ImGui::Dummy(ImVec2(width, 0));
    card.end();
    ui::gap(28);
}

void App::other_keys_section(float width) {
    const ui::Palette& p = ui::palette();
    const Texts& t = texts();
    ui::text(t.bindings_other, Font::Semibold, ui::size::kDetail, p.secondary);
    ui::gap(10);
    Card card(width);
    bool first = true;
    for (size_t i = 0; i < wp::keymap::kActionCount; i++) {
        const wp::keymap::ActionInfo& info = wp::keymap::action(i);
        if (info.buttons != 0) {
            continue;
        }
        if (!first) {
            inset_separator(width);
        }
        first = false;
        ImGui::PushID(static_cast<int>(i));
        row(width, action_name(info.name), action_detail(info.name), 220.0f + 8.0f + 76.0f, 34.0f, [&] {
            key_binding_chip(i, 220.0f);
            ImGui::SameLine(0, px(8));
            if (ui::button(t.keys_clear, Kind::Ghost, 76.0f, true, 34.0f)) {
                stop_capture();
                store(wp::keymap::setting_key(i), "");
            }
        });
        ImGui::PopID();
    }
    card.end();
    ui::gap(28);
}
