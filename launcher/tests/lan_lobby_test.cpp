#include "lan_lobby.h"
#include "wp/invite.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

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

Snapshot wait_for(const Lobby& lobby, Status status, size_t count = 0, std::chrono::milliseconds timeout = 6s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        Snapshot snapshot = lobby.snapshot();
        if ((snapshot.status == status && (count == 0 || snapshot.players.size() == count)) || snapshot.status == Status::Error) {
            return snapshot;
        }
        std::this_thread::sleep_for(10ms);
    }
    return lobby.snapshot();
}

class SilentClient {
public:
    explicit SilentClient(uint16_t port) {
#ifdef _WIN32
        WSADATA info{};
        check(WSAStartup(MAKEWORD(2, 2), &info) == 0, "initialize silent client networking");
#endif
        socket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#ifdef _WIN32
        check(socket_ != INVALID_SOCKET, "create silent client socket");
#else
        check(socket_ >= 0, "create silent client socket");
#endif
        sockaddr_in remote{};
        remote.sin_family = AF_INET;
        remote.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        remote.sin_port = htons(port);
        check(connect(socket_, reinterpret_cast<const sockaddr*>(&remote), sizeof remote) == 0, "connect silent client");
        char byte = 0;
        check(readable(2s) && recv(socket_, &byte, 1, 0) == 1,
              "receive the host's challenge without answering");
    }

    ~SilentClient() {
#ifdef _WIN32
        closesocket(socket_);
        WSACleanup();
#else
        close(socket_);
#endif
    }

    bool wait_for_close() const {
        const auto deadline = std::chrono::steady_clock::now() + 4s;
        while (std::chrono::steady_clock::now() < deadline) {
            if (!readable(100ms)) {
                continue;
            }
            char data[64];
            auto received = recv(socket_, data, sizeof data, 0);
            if (received <= 0) {
                return received == 0;
            }
        }
        return false;
    }

private:
    bool readable(std::chrono::milliseconds wait) const {
        fd_set read;
        FD_ZERO(&read);
        FD_SET(socket_, &read);
        timeval timeout{static_cast<long>(wait.count() / 1000), static_cast<long>(wait.count() % 1000 * 1000)};
#ifdef _WIN32
        const int capacity = 0;
#else
        const int capacity = socket_ + 1;
#endif
        return select(capacity, &read, nullptr, nullptr, &timeout) == 1;
    }

#ifdef _WIN32
    SOCKET socket_;
#else
    int socket_;
#endif
};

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

    wp::invite::Invite wrong_secret;
    check(wp::invite::decode(open_room.invite, wrong_secret) && wrong_secret.kind == wp::invite::Kind::Room, "room code uses the shared format");
    check(wrong_secret.language == 2 && wrong_secret.pal60 == 0 && wrong_secret.port == host_port, "room code carries the host match settings");
    wrong_secret.secret[0] ^= 1;
    extra.join(wp::invite::encode(wrong_secret), first_guest_port, kBuild);
    Snapshot rejected = wait_for(extra, Status::Error);
    check(rejected.status == Status::Error && rejected.error != lan_lobby::Error::InvalidInvite && host.snapshot().players.size() == 1, "reject incorrect room secret");

    std::string damaged = open_room.invite;
    damaged.back() = damaged.back() == '0' ? '1' : '0';
    extra.join(damaged, first_guest_port, kBuild);
    Snapshot damaged_result = wait_for(extra, Status::Error);
    check(damaged_result.status == Status::Error && damaged_result.error == lan_lobby::Error::InvalidInvite, "reject a damaged code");

    wp::invite::Invite direct = wrong_secret;
    direct.kind = wp::invite::Kind::Direct;
    extra.join(wp::invite::encode(direct), first_guest_port, kBuild);
    Snapshot direct_result = wait_for(extra, Status::Error);
    check(direct_result.status == Status::Error && direct_result.error == lan_lobby::Error::InvalidInvite, "reject a code that is not for a room");

    extra.join(open_room.invite, first_guest_port, "test 2");
    Snapshot mismatch = wait_for(extra, Status::Error);
    check(mismatch.status == Status::Error && mismatch.error == lan_lobby::Error::VersionMismatch && host.snapshot().players.size() == 1,
          "reject different build");

    first.join(open_room.invite, 0, kBuild);
    Snapshot duplicate = wait_for(first, Status::Error);
    check(duplicate.status == Status::Error && duplicate.error == lan_lobby::Error::DuplicatePort, "reject duplicate endpoint");

    SilentClient silent(static_cast<uint16_t>(host_port));
    first.join(open_room.invite, first_guest_port, kBuild);
    Snapshot first_join = wait_for(first, Status::Waiting, 2, 2s);
    check(first_join.status == Status::Waiting && first_join.players.size() == 2, "join while another client stalls its handshake");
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

    check(silent.wait_for_close() && host.snapshot().status == Status::Waiting, "expire a silent handshake while the room stays open");
    SilentClient silent_during_start(static_cast<uint16_t>(host_port));
    host.start_match();
    Snapshot starting_host = wait_for(host, Status::Ready, 0, 2s);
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
