#include "lan_lobby.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace {

using namespace std::chrono_literals;
using lan_lobby::Lobby;
using lan_lobby::Snapshot;
using lan_lobby::Status;

constexpr const char* kBuild = "test 1";

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

Snapshot wait_for(const Lobby& lobby, Status status, size_t count = 0) {
    const auto deadline = std::chrono::steady_clock::now() + 6s;
    while (std::chrono::steady_clock::now() < deadline) {
        Snapshot snapshot = lobby.snapshot();
        if ((snapshot.status == status && (count == 0 || snapshot.players.size() == count)) || snapshot.status == Status::Error) {
            return snapshot;
        }
        std::this_thread::sleep_for(10ms);
    }
    return lobby.snapshot();
}

}

int main() {
    const auto adapters = lan_lobby::local_addresses();
    check(std::find(adapters.begin(), adapters.end(), "127.0.0.1") != adapters.end(), "list loopback address");

    Lobby host;
    Lobby first;
    Lobby second;
    Lobby third;
    Lobby extra;
    const lan_lobby::MatchSettings match{6, 2, false};
    host.host("127.0.0.1", 0, kBuild, match);
    Snapshot open_room = wait_for(host, Status::Waiting, 1);
    check(open_room.status == Status::Waiting && !open_room.invite.empty(), "create room");
    const std::string& host_address = open_room.players.front();
    const unsigned host_port = std::stoul(host_address.substr(host_address.find(':') + 1));
    const uint16_t first_guest_port = host_port >= 41272 && host_port <= 41275 ? 41276 : 41272;

    std::string invalid = open_room.invite;
    invalid.back() = invalid.back() == '0' ? '1' : '0';
    extra.join(invalid, first_guest_port, kBuild);
    check(wait_for(extra, Status::Error).status == Status::Error && host.snapshot().players.size() == 1, "reject incorrect room secret");

    extra.join(open_room.invite, first_guest_port, "test 2");
    Snapshot mismatch = wait_for(extra, Status::Error);
    check(mismatch.status == Status::Error && mismatch.error == lan_lobby::Error::VersionMismatch && host.snapshot().players.size() == 1,
          "reject different build");

    first.join(open_room.invite, 0, kBuild);
    Snapshot duplicate = wait_for(first, Status::Error);
    check(duplicate.status == Status::Error && duplicate.error == lan_lobby::Error::DuplicatePort, "reject duplicate endpoint");

    first.join(open_room.invite, first_guest_port, kBuild);
    check(wait_for(first, Status::Waiting, 2).players.size() == 2, "join first client");
    second.join(open_room.invite, first_guest_port + 1, kBuild);
    check(wait_for(first, Status::Waiting, 3).players.size() == 3 && wait_for(second, Status::Waiting, 3).players.size() == 3, "distribute roster");
    second.cancel();
    check(wait_for(host, Status::Waiting, 2).players.size() == 2 && wait_for(first, Status::Waiting, 2).players.size() == 2, "remove cancelled player");
    third.join(open_room.invite, first_guest_port + 2, kBuild);
    check(wait_for(third, Status::Waiting, 3).players.size() == 3, "join third client");
    second.join(open_room.invite, first_guest_port + 1, kBuild);
    check(wait_for(second, Status::Waiting, 4).players.size() == 4, "fill four slots");
    extra.join(open_room.invite, first_guest_port + 3, kBuild);
    Snapshot full = wait_for(extra, Status::Error);
    check(full.status == Status::Error && full.error == lan_lobby::Error::Full, "reject fifth player");

    host.start_match();
    Snapshot starting_host = wait_for(host, Status::Ready);
    check(starting_host.status == Status::Ready && starting_host.launch.slot == 0 && starting_host.launch.match.input_delay == match.input_delay &&
              lan_lobby::kMatchLanguages[starting_host.launch.match.language] == "fr" && !starting_host.launch.match.pal60 &&
              starting_host.launch.local_ipv4 == "127.0.0.1" &&
              starting_host.launch.secret.size() == 64 && open_room.invite.find(starting_host.launch.secret) == std::string::npos,
          "host match handoff");
    const Lobby* guests[] = {&first, &third, &second};
    for (uint32_t i = 0; i < 3; ++i) {
        Snapshot starting_guest = wait_for(*guests[i], Status::Ready);
        check(starting_guest.status == Status::Ready && starting_guest.launch.slot == i + 1 &&
                  starting_guest.launch.addresses == starting_host.launch.addresses && starting_guest.launch.secret == starting_host.launch.secret &&
                  starting_guest.launch.local_ipv4 == starting_host.launch.local_ipv4 &&
                  starting_guest.launch.match.input_delay == match.input_delay &&
                  lan_lobby::kMatchLanguages[starting_guest.launch.match.language] == "fr" && !starting_guest.launch.match.pal60,
              "guest match handoff");
    }
    host.cancel();
    check(host.snapshot().status == Status::Idle && host.snapshot().launch.secret.empty(), "clear finished room");
}
