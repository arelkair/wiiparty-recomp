#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "layout.h"
#include "prefs.h"
#include "subprocess.h"
#include "texts.h"

namespace {

constexpr const char* kLanBuild = WP_LAUNCHER_VERSION " " WP_LAUNCHER_BUILD;

std::string adapter_label(const std::string& ip) {
    unsigned first = 0;
    unsigned second = 0;
    std::sscanf(ip.c_str(), "%u.%u", &first, &second);
    if (first == 100 && second >= 64 && second <= 127) {
        return ip + "  (Tailscale)";
    }
    if (first == 26) {
        return ip + "  (Radmin VPN)";
    }
    if (first == 25) {
        return ip + "  (Hamachi)";
    }
    if (first == 127) {
        return ip + "  (this PC only)";
    }
    if (first == 169 && second == 254) {
        return ip + "  (no network)";
    }
    return ip;
}

template <typename Draw>
void field(float width, Draw draw) {
    const ui::Palette& p = ui::palette();
    ui::push_font(Font::Regular, ui::size::kBody);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(14), std::round((px(36) - ImGui::GetFontSize()) * 0.5f)));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(10));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, p.control);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, p.control_hover);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, p.control_active);
    ImGui::PushStyleColor(ImGuiCol_Text, p.text);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, p.tertiary);
    ImGui::SetNextItemWidth(px(width));
    draw();
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(3);
    ui::pop_font();
}

}

void App::lan_refresh_addresses() {
    lan_addresses_ = lan_lobby::local_addresses();
    lan_address_index_ = 0;
    const std::string saved = pref("lan_address");
    auto found = std::find(lan_addresses_.begin(), lan_addresses_.end(), saved);
    if (found != lan_addresses_.end()) {
        lan_address_index_ = static_cast<size_t>(found - lan_addresses_.begin());
    }
    int port = std::atoi(pref("lan_port").c_str());
    lan_port_ = port > 0 && port <= 65535 ? port : lan_lobby::kDefaultPort;
    int delay = std::atoi(pref("lan_input_delay").c_str());
    lan_input_delay_ = delay >= static_cast<int>(lan_lobby::kMinInputDelay) && delay <= static_cast<int>(lan_lobby::kMaxInputDelay)
                           ? delay
                           : static_cast<int>(lan_lobby::kDefaultInputDelay);
}

bool App::lan_active() const {
    lan_lobby::Status status = lan_lobby_.snapshot().status;
    return status != lan_lobby::Status::Idle && status != lan_lobby::Status::Error;
}

void App::lan_update() {
    lan_lobby::Snapshot room = lan_lobby_.snapshot();
    if (room.status != lan_lobby::Status::Ready) {
        return;
    }
    const auto& launch = room.launch;
    std::error_code ec;
    const auto logs = std::filesystem::absolute(project_.root / "logs", ec);
    if (!ec) {
        std::filesystem::create_directories(logs, ec);
    }
    const std::string filename = "lan-player-" + std::to_string(launch.slot + 1) + ".log";
    bool started = !ec && start_detached(utf8_of(project_.executable()), project_.root, {
        {"WP_DETERMINISTIC", "1"}, {"WP_NET_ADDRS", launch.addresses}, {"WP_NET_SLOT", std::to_string(launch.slot)},
        {"WP_NET_SECRET", launch.secret}, {"WP_NET_BIND_LOCAL", "1"}, {"WP_NET_SHOW_ERRORS", "1"},
        {"WP_NET_LANGUAGE", "en"}, {"WP_NET_PAL60", "1"}, {"WP_INPUT_DELAY", std::to_string(launch.input_delay)},
        {"WP_LOG_FILE", utf8_of(logs / filename)}
    });
    lan_lobby_.cancel();
    if (started) {
        quit_ = true;
    } else {
        lan_error_ = "Could not launch the match. Check that the game is installed.";
    }
}

void App::multiplayer_page(float width) {
    using Status = lan_lobby::Status;
    const ui::Palette& p = ui::palette();
    const Texts& t = texts();
    heading(t.page_multiplayer,
            "Play with up to four players on the same network, or over the internet with a shared VPN such as Tailscale. "
            "Every PC needs the same version of Wii Party Recomp and plays with its own keyboard, mouse or controller.",
            width);
    if (lan_addresses_.empty() && !lan_scanned_) {
        lan_refresh_addresses();
        lan_scanned_ = true;
    }
    lan_lobby::Snapshot room = lan_lobby_.snapshot();
    bool idle = room.status == Status::Idle || room.status == Status::Error;
    bool valid_port = lan_port_ > 0 && lan_port_ <= 65535;

    ui::text("Room", Font::Semibold, ui::size::kDetail, p.secondary);
    ui::gap(10);
    Card card(width);
    if (idle) {
        row(width, "Host a room", "Creates a room on this PC. Share the invitation with your players.", 150.0f, 36.0f, [&] {
            if (ui::button("Create room", Kind::Primary, 150.0f, valid_port && !lan_addresses_.empty())) {
                lan_error_.clear();
                lan_lobby_.host(lan_addresses_[lan_address_index_], static_cast<uint16_t>(lan_port_), kLanBuild,
                                static_cast<uint32_t>(lan_input_delay_));
            }
        });
        inset_separator(width);
        row(width, "Join a room", "Paste the invitation the host sent you.", 330.0f, 36.0f, [&] {
            field(220.0f, [&] { ImGui::InputTextWithHint("##invite", "WP1-...", lan_invite_, sizeof lan_invite_); });
            ImGui::SameLine(0, px(10));
            if (ui::button("Join", Kind::Secondary, 100.0f, valid_port && *lan_invite_)) {
                lan_error_.clear();
                lan_lobby_.join(lan_invite_, static_cast<uint16_t>(lan_port_), kLanBuild);
                std::memset(lan_invite_, 0, sizeof lan_invite_);
            }
        });
    } else if (room.status == Status::Connecting) {
        row(width, "Connecting to the room...", nullptr, 110.0f, 36.0f, [&] {
            if (ui::button("Cancel", Kind::Secondary, 110.0f)) {
                lan_lobby_.cancel();
            }
        });
    } else if (room.status == Status::Waiting || room.status == Status::Starting) {
        bool hosting = !room.invite.empty();
        for (size_t i = 0; i < room.players.size(); ++i) {
            std::string label = "Player " + std::to_string(i + 1) + (i == 0 ? "  (host)" : "");
            row(width, label.c_str(), room.players[i].c_str(), 0.0f, 24.0f, [] {});
            inset_separator(width);
        }
        if (room.status == Status::Starting) {
            row(width, "Starting the match...", nullptr, 0.0f, 36.0f, [] {});
        } else if (hosting) {
            std::string detail = std::to_string(room.players.size()) + " of 4 players. The invitation expires in ten minutes.";
            row(width, "Invitation", detail.c_str(), 330.0f, 36.0f, [&] {
                if (ui::button(lan_copied_ ? "Copied" : "Copy invitation", Kind::Secondary, 150.0f)) {
                    SDL_SetClipboardText(room.invite.c_str());
                    lan_copied_ = true;
                }
                ImGui::SameLine(0, px(10));
                if (ui::button("Start match", Kind::Primary, 170.0f, room.players.size() >= 2)) {
                    lan_lobby_.start_match();
                }
            });
            inset_separator(width);
            row(width, "Close the room", "Players in the room are sent back.", 150.0f, 36.0f, [&] {
                if (ui::button("Close room", Kind::Secondary, 150.0f)) {
                    lan_lobby_.cancel();
                    lan_copied_ = false;
                }
            });
        } else {
            row(width, "Waiting for the host to start the match.", nullptr, 150.0f, 36.0f, [&] {
                if (ui::button("Leave room", Kind::Secondary, 150.0f)) {
                    lan_lobby_.cancel();
                }
            });
        }
    }
    card.end();
    std::string error = !room.error.empty() ? room.error : lan_error_;
    if (idle && !error.empty()) {
        ui::gap(10);
        ui::text(error.c_str(), Font::Regular, ui::size::kDetail, p.danger, width);
    }
    if (!idle) {
        lan_copied_ = lan_copied_ && room.status == Status::Waiting;
    }
    ui::gap(28);

    ui::text("Connection", Font::Semibold, ui::size::kDetail, p.secondary);
    ui::gap(10);
    Card settings(width);
    std::vector<std::string> labels;
    for (const std::string& ip : lan_addresses_) {
        labels.push_back(adapter_label(ip));
    }
    if (labels.empty()) {
        labels.push_back("No network found");
    }
    row(width, "Network address", "The address other players reach this PC at. For internet play, pick the VPN address.", 300.0f, 36.0f, [&] {
        int index = static_cast<int>(lan_address_index_);
        ImGui::BeginDisabled(!idle || lan_addresses_.empty());
        if (ui::dropdown("address", labels, index, 200.0f) && !lan_addresses_.empty()) {
            lan_address_index_ = static_cast<size_t>(index);
            set_pref("lan_address", lan_addresses_[lan_address_index_]);
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0, px(10));
        if (ui::button("Refresh", Kind::Secondary, 90.0f, idle)) {
            lan_refresh_addresses();
        }
    });
    inset_separator(width);
    row(width, "Port", "Used for the room (TCP) and the game (UDP). Allow it in the firewall if Windows asks. Default 41271.", 120.0f, 36.0f, [&] {
        ImGui::BeginDisabled(!idle);
        field(120.0f, [&] {
            if (ImGui::InputInt("##port", &lan_port_, 0, 0) && lan_port_ > 0 && lan_port_ <= 65535) {
                set_pref("lan_port", std::to_string(lan_port_));
            }
        });
        ImGui::EndDisabled();
    });
    inset_separator(width);
    std::vector<std::string> delays;
    for (uint32_t delay = lan_lobby::kMinInputDelay; delay <= lan_lobby::kMaxInputDelay; ++delay) {
        delays.push_back(std::to_string(delay) + " frames");
    }
    row(width, "Input delay", "The host's value applies to everyone. Raise it if the game stutters over a slow connection; 4 suits most networks.",
        200.0f, 36.0f, [&] {
            int index = lan_input_delay_ - static_cast<int>(lan_lobby::kMinInputDelay);
            ImGui::BeginDisabled(!idle);
            if (ui::dropdown("delay", delays, index, 200.0f)) {
                lan_input_delay_ = index + static_cast<int>(lan_lobby::kMinInputDelay);
                set_pref("lan_input_delay", std::to_string(lan_input_delay_));
            }
            ImGui::EndDisabled();
        });
    settings.end();
    ui::gap(14);
    ui::text("Each player's game writes a log to logs/lan-player-N.log. After a disconnect, open a new room.", Font::Regular,
             ui::size::kDetail, p.tertiary, width);
}
