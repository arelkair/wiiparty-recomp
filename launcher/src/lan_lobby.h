#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace lan_lobby {

constexpr uint16_t kDefaultPort = 41271;
constexpr uint32_t kDefaultInputDelay = 4;
constexpr uint32_t kMinInputDelay = 2;
constexpr uint32_t kMaxInputDelay = 8;

inline constexpr std::array<std::string_view, 6> kMatchLanguages{"en", "de", "fr", "es", "it", "nl"};

struct MatchSettings {
    uint32_t input_delay = kDefaultInputDelay;
    uint8_t language = 0;
    bool pal60 = true;
};

enum class Status { Idle, Connecting, Waiting, Starting, Ready, Error };

enum class Error { None, InvalidAddress, CannotOpen, NoRandom, PlayerLeft, ConnectionClosed, HostExpired, InvalidInvite, Unreachable, CannotJoin, VersionMismatch, Full, DuplicatePort, GuestExpired, RoomGone };

struct Launch {
    std::string addresses;
    uint32_t slot = 0;
    std::string secret;
    std::string local_ipv4;
    MatchSettings match;
};

struct Snapshot {
    Status status = Status::Idle;
    std::string invite;
    std::vector<std::string> players;
    Error error = Error::None;
    Launch launch;
};

std::vector<std::string> local_addresses();

class Lobby {
public:
    ~Lobby();

    void host(std::string ipv4, uint16_t port, std::string_view build, MatchSettings match = {});
    void join(std::string invite, uint16_t local_udp_port, std::string_view build);
    void start_match();
    void cancel();
    Snapshot snapshot() const;

private:
    void publish(Snapshot snapshot);
    void host_worker(std::string ipv4, uint16_t port, uint64_t build, MatchSettings match);
    void join_worker(std::string invite, uint16_t local_udp_port, uint64_t build);

    mutable std::mutex mutex_;
    Snapshot snapshot_;
    std::atomic<bool> cancelled_{false};
    std::atomic<bool> start_requested_{false};
    std::thread worker_;
};

}
