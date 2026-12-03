#include "app.h"

#include <cstring>

#include "subprocess.h"

namespace {

constexpr const char* kLanBuild = WP_LAUNCHER_VERSION " " WP_LAUNCHER_BUILD;

}

void App::lan_modal() {
    if (!lan_open_) {
        return;
    }
    constexpr const char* popup = "LAN multiplayer";
    if (!ImGui::IsPopupOpen(popup)) {
        ImGui::OpenPopup(popup);
    }
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ui::px(470), 0));
    if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        return;
    }

    using Status = lan_lobby::Status;
    lan_lobby::Snapshot room = lan_lobby_.snapshot();
    if (room.status == Status::Idle || room.status == Status::Error) {
        ImGui::TextWrapped("Use the same local network or mesh VPN on all PCs. Share the invitation only with your players.");
        ImGui::Spacing();
        const char* address = lan_addresses_.empty() ? "No IPv4 address" : lan_addresses_[lan_address_index_].c_str();
        if (ImGui::BeginCombo("Host address", address)) {
            for (size_t index = 0; index < lan_addresses_.size(); ++index) {
                if (ImGui::Selectable(lan_addresses_[index].c_str(), index == lan_address_index_)) {
                    lan_address_index_ = index;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::InputInt("Local port", &lan_port_, 0);
        bool valid_port = lan_port_ > 0 && lan_port_ <= 65535;
        if (ui::button("Create room", ui::Kind::Secondary, 155.0f, valid_port && !lan_addresses_.empty())) {
            lan_lobby_.host(address, static_cast<uint16_t>(lan_port_), kLanBuild);
        }
        ImGui::Separator();
        ImGui::InputText("Invitation", lan_invite_, sizeof lan_invite_);
        if (ui::button("Join room", ui::Kind::Secondary, 155.0f, valid_port && *lan_invite_)) {
            lan_lobby_.join(lan_invite_, static_cast<uint16_t>(lan_port_), kLanBuild);
            std::memset(lan_invite_, 0, sizeof lan_invite_);
        }
    } else if (room.status == Status::Connecting) {
        ImGui::TextUnformatted("Connecting to the room...");
    } else if (room.status == Status::Waiting) {
        ImGui::Text("Players in room: %zu / 4", room.players.size());
        for (const std::string& player : room.players) {
            ImGui::BulletText("%s", player.c_str());
        }
        if (!room.invite.empty()) {
            if (ui::button("Copy invitation", ui::Kind::Secondary, 155.0f)) {
                SDL_SetClipboardText(room.invite.c_str());
            }
            ImGui::SameLine();
            if (ui::button("Start match", ui::Kind::Primary, 155.0f, room.players.size() >= 2)) {
                lan_lobby_.start_match();
            }
        } else {
            ImGui::TextUnformatted("Waiting for the host to start the match.");
        }
    } else if (room.status == Status::Starting) {
        ImGui::TextUnformatted("Starting the match...");
    } else if (room.status == Status::Ready) {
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
            {"WP_NET_LANGUAGE", "en"}, {"WP_NET_PAL60", "1"}, {"WP_INPUT_DELAY", "4"},
            {"WP_LOG_FILE", utf8_of(logs / filename)}
        });
        lan_lobby_.cancel();
        lan_open_ = false;
        ImGui::CloseCurrentPopup();
        if (started) {
            quit_ = true;
        } else {
            result_ = "Could not launch the LAN match.";
            outcome_ = Outcome::Failure;
        }
        ImGui::EndPopup();
        return;
    }
    if (!room.error.empty()) {
        ImGui::TextWrapped("%s", room.error.c_str());
    }
    if (ui::button("Close room setup", ui::Kind::Ghost, 155.0f)) {
        lan_lobby_.cancel();
        std::memset(lan_invite_, 0, sizeof lan_invite_);
        lan_open_ = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
