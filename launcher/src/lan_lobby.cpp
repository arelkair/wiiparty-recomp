#include "lan_lobby.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <list>
#include <string_view>
#include <utility>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "wp/crypto.h"

namespace lan_lobby {

namespace {

namespace crypto = wp::crypto;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

#ifdef _WIN32
using Descriptor = SOCKET;
using SocketLength = int;
constexpr Descriptor kInvalidSocket = INVALID_SOCKET;
#else
using Descriptor = int;
using SocketLength = socklen_t;
constexpr Descriptor kInvalidSocket = -1;
#endif

constexpr size_t kMaxPlayers = 4;
constexpr size_t kMaxPendingPeers = 16;
constexpr auto kIoTimeout = 3s;
constexpr auto kRoomTimeout = 10min;
constexpr uint8_t kProtocol[] = {'W', 'P', 'L', 3};
constexpr char kInvitePrefix[] = "WP1-";
constexpr size_t kEndpointSize = 6;
constexpr size_t kNonceSize = 16;
constexpr size_t kRosterHeaderSize = 6;
constexpr size_t kPayloadSize = kRosterHeaderSize + kMaxPlayers * kEndpointSize;
constexpr size_t kPacketSize = kPayloadSize + crypto::kOverhead;
using Key = std::array<uint8_t, crypto::kKeySize>;
using Payload = std::array<uint8_t, kPayloadSize>;

enum Message : uint8_t { Join = 1, Roster, Full, Duplicate, Prepare, Acknowledge, Start, Closed, Mismatch };

struct Network {
    Network() {
#ifdef _WIN32
        WSADATA info{};
        ready = WSAStartup(MAKEWORD(2, 2), &info) == 0;
#endif
    }

    ~Network() {
#ifdef _WIN32
        if (ready) {
            WSACleanup();
        }
#endif
    }

    bool ready = true;
};

struct Socket {
    explicit Socket(Descriptor value = kInvalidSocket) : fd(value) {}
    Socket(Socket&& other) noexcept : fd(std::exchange(other.fd, kInvalidSocket)) {}
    Socket& operator=(Socket&& other) noexcept {
        if (this != &other) {
            close();
            fd = std::exchange(other.fd, kInvalidSocket);
        }
        return *this;
    }
    ~Socket() { close(); }
    explicit operator bool() const { return fd != kInvalidSocket; }

    void close() {
        if (fd == kInvalidSocket) {
            return;
        }
#ifdef _WIN32
        closesocket(fd);
#else
        ::close(fd);
#endif
        fd = kInvalidSocket;
    }

    Descriptor fd;
};

struct Endpoint {
    sockaddr_in address{};
};

struct Peer {
    Socket socket;
    Endpoint endpoint;
    crypto::Channel channel;
};

bool nonblocking(const Socket& socket) {
#ifdef _WIN32
    u_long enabled = 1;
    return ioctlsocket(socket.fd, FIONBIO, &enabled) == 0;
#else
    int flags = fcntl(socket.fd, F_GETFL);
    return flags != -1 && fcntl(socket.fd, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

bool pending() {
#ifdef _WIN32
    int error = WSAGetLastError();
    return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS || error == WSAEINTR;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS || errno == EINTR;
#endif
}

int poll(const Socket& socket, bool write, std::chrono::milliseconds wait) {
#ifndef _WIN32
    if (socket.fd >= FD_SETSIZE) {
        return -1;
    }
#endif
    fd_set descriptors;
    fd_set errors;
    FD_ZERO(&descriptors);
    FD_ZERO(&errors);
    FD_SET(socket.fd, &descriptors);
    FD_SET(socket.fd, &errors);
    timeval timeout{};
    timeout.tv_usec = static_cast<long>(wait.count() * 1000);
#ifdef _WIN32
    const int capacity = 0;
#else
    const int capacity = socket.fd + 1;
#endif
    int result = select(capacity, write ? nullptr : &descriptors, write ? &descriptors : nullptr, &errors, &timeout);
    if (result > 0 && FD_ISSET(socket.fd, &errors)) {
        return -1;
    }
    return result < 0 && pending() ? 0 : result;
}

bool await(const Socket& socket, bool write, Clock::time_point deadline, const std::atomic<bool>& cancelled) {
    while (!cancelled && Clock::now() < deadline) {
        int ready = poll(socket, write, 30ms);
        if (ready != 0) {
            return ready > 0;
        }
    }
    return false;
}

enum class Transfer { Waiting, Complete, Failed };

Transfer transfer_once(const Socket& socket, uint8_t* data, size_t count, size_t& offset, bool write) {
    char* bytes = reinterpret_cast<char*>(data + offset);
    const int remaining = static_cast<int>(count - offset);
#ifdef MSG_NOSIGNAL
    constexpr int send_flags = MSG_NOSIGNAL;
#else
    constexpr int send_flags = 0;
#endif
    auto transferred = write ? send(socket.fd, bytes, remaining, send_flags) : recv(socket.fd, bytes, remaining, 0);
    if (transferred > 0) {
        offset += static_cast<size_t>(transferred);
        return offset == count ? Transfer::Complete : Transfer::Waiting;
    }
    return transferred < 0 && pending() ? Transfer::Waiting : Transfer::Failed;
}

bool transfer(const Socket& socket, uint8_t* data, size_t count, bool write, const std::atomic<bool>& cancelled,
              Clock::duration timeout) {
    const auto deadline = Clock::now() + timeout;
    size_t offset = 0;
    while (offset < count && await(socket, write, deadline, cancelled)) {
        if (transfer_once(socket, data, count, offset, write) == Transfer::Failed) {
            return false;
        }
    }
    return offset == count;
}

bool valid_ip(const in_addr& address) {
    uint32_t ipv4 = ntohl(address.s_addr);
    return (ipv4 >> 24) != 0 && (ipv4 >> 24) < 224;
}

bool endpoint(std::string_view ip, uint16_t port, Endpoint& value) {
    if (ip.empty() || ip.size() > 15 || ip.find('\0') != ip.npos) {
        return false;
    }
    value.address.sin_family = AF_INET;
    value.address.sin_port = htons(port);
    std::string text(ip);
    return inet_pton(AF_INET, text.c_str(), &value.address.sin_addr) == 1 && valid_ip(value.address.sin_addr);
}

std::string ipv4(const Endpoint& endpoint) {
    char text[INET_ADDRSTRLEN]{};
    if (!inet_ntop(AF_INET, &endpoint.address.sin_addr, text, sizeof text)) {
        return {};
    }
    return text;
}

std::string address_text(const Endpoint& endpoint) {
    return ipv4(endpoint) + ':' + std::to_string(ntohs(endpoint.address.sin_port));
}

bool same_endpoint(const Endpoint& a, const Endpoint& b) {
    return a.address.sin_addr.s_addr == b.address.sin_addr.s_addr && a.address.sin_port == b.address.sin_port;
}

std::string hex(const Key& key) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(key.size() * 2);
    for (uint8_t byte : key) {
        result += digits[byte >> 4];
        result += digits[byte & 15];
    }
    return result;
}

bool parse_invite(std::string_view invite, Endpoint& host, Key& key) {
    constexpr auto whitespace = " \t\r\n";
    size_t first = invite.find_first_not_of(whitespace);
    if (first == invite.npos) {
        return false;
    }
    invite = invite.substr(first, invite.find_last_not_of(whitespace) - first + 1);
    constexpr size_t prefix_size = sizeof kInvitePrefix - 1;
    if (invite.substr(0, prefix_size) != kInvitePrefix || invite.size() > 90) {
        return false;
    }
    size_t colon = invite.find(':', prefix_size);
    size_t separator = invite.find('-', prefix_size);
    if (colon == invite.npos || separator == invite.npos || separator <= colon + 1 || invite.size() - separator - 1 != key.size() * 2) {
        return false;
    }
    const char* end = invite.data() + separator;
    unsigned port = 0;
    auto parsed = std::from_chars(invite.data() + colon + 1, end, port);
    std::string secret(invite.substr(separator + 1));
    bool okay = parsed.ec == std::errc{} && parsed.ptr == end && port > 0 && port <= UINT16_MAX &&
                endpoint(invite.substr(prefix_size, colon - prefix_size), static_cast<uint16_t>(port), host) &&
                crypto::parse_secret(secret.c_str(), key.data());
    crypto::wipe(secret.data(), secret.size());
    return okay;
}

bool read_address(const Socket& socket, Endpoint& endpoint) {
    SocketLength size = sizeof endpoint.address;
    return getsockname(socket.fd, reinterpret_cast<sockaddr*>(&endpoint.address), &size) == 0;
}

Socket listen_at(Endpoint& local) {
    Socket socket(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (!socket || !nonblocking(socket)) {
        return Socket();
    }
    int enabled = 1;
#ifdef _WIN32
    constexpr int option = SO_EXCLUSIVEADDRUSE;
#else
    constexpr int option = SO_REUSEADDR;
#endif
    if (setsockopt(socket.fd, SOL_SOCKET, option, reinterpret_cast<const char*>(&enabled), sizeof enabled) != 0 ||
        bind(socket.fd, reinterpret_cast<const sockaddr*>(&local.address), sizeof local.address) != 0 ||
        listen(socket.fd, static_cast<int>(kMaxPlayers)) != 0 || !read_address(socket, local)) {
        return Socket();
    }
    return socket;
}

Socket connect_to(const Endpoint& remote, const std::atomic<bool>& cancelled) {
    Socket socket(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (!socket || !nonblocking(socket)) {
        return Socket();
    }
    if (connect(socket.fd, reinterpret_cast<const sockaddr*>(&remote.address), sizeof remote.address) != 0) {
        if (!pending() || !await(socket, true, Clock::now() + kIoTimeout, cancelled)) {
            return Socket();
        }
        int error = 0;
        SocketLength size = sizeof error;
        if (getsockopt(socket.fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size) != 0 || error != 0) {
            return Socket();
        }
    }
    return socket;
}

void derive_channel(const Key& room, const uint8_t* challenge, const uint8_t* client_nonce, bool host, crypto::Channel& channel) {
    std::array<uint8_t, sizeof kProtocol + kNonceSize * 2> transcript{};
    std::copy_n(challenge, sizeof kProtocol + kNonceSize, transcript.data());
    std::copy_n(client_nonce, kNonceSize, transcript.data() + sizeof kProtocol + kNonceSize);
    crypto::keyed_hash(room.data(), transcript.data(), transcript.size(), channel.key, sizeof channel.key);
    channel.send_id = host ? 0 : 1;
    channel.ready = true;
}

bool join_handshake(const Socket& socket, const Key& room, crypto::Channel& channel, const std::atomic<bool>& cancelled) {
    std::array<uint8_t, sizeof kProtocol + kNonceSize> challenge{};
    std::array<uint8_t, kNonceSize> client_nonce{};
    if (!crypto::random_bytes(client_nonce.data(), client_nonce.size()) ||
        !transfer(socket, challenge.data(), challenge.size(), false, cancelled, kIoTimeout) ||
        !std::equal(std::begin(kProtocol), std::end(kProtocol), challenge.begin()) ||
        !transfer(socket, client_nonce.data(), client_nonce.size(), true, cancelled, kIoTimeout)) {
        return false;
    }
    derive_channel(room, challenge.data(), client_nonce.data(), false, channel);
    return true;
}

using Packet = std::array<uint8_t, kPacketSize>;

Packet seal_message(Peer& peer, const Payload& payload) {
    Packet packet{};
    crypto::seal(peer.channel, kProtocol, sizeof kProtocol, payload.data(), payload.size(), packet.data());
    return packet;
}

bool open_message(Peer& peer, const Packet& packet, Payload& payload) {
    size_t length = 0;
    return crypto::open(peer.channel, static_cast<uint8_t>(peer.channel.send_id ^ 1), kProtocol, sizeof kProtocol,
                        packet.data(), packet.size(), payload.data(), length) &&
           length == payload.size();
}

struct PendingPeer {
    enum class Phase { Challenge, Nonce, Request, Rejection };

    explicit PendingPeer(Peer peer) : peer(std::move(peer)) {
        std::copy_n(kProtocol, sizeof kProtocol, challenge.data());
    }

    bool advance(const Key& room, Payload& request) {
        if (Clock::now() >= deadline) {
            return false;
        }
        switch (phase) {
        case Phase::Challenge: {
            Transfer result = transfer_once(peer.socket, challenge.data(), challenge.size(), offset, true);
            if (result == Transfer::Complete) {
                phase = Phase::Nonce;
                offset = 0;
            }
            return result != Transfer::Failed;
        }
        case Phase::Nonce: {
            Transfer result = transfer_once(peer.socket, nonce.data(), nonce.size(), offset, false);
            if (result == Transfer::Complete) {
                derive_channel(room, challenge.data(), nonce.data(), true, peer.channel);
                phase = Phase::Request;
                offset = 0;
            }
            return result != Transfer::Failed;
        }
        case Phase::Request: {
            Transfer result = transfer_once(peer.socket, packet.data(), packet.size(), offset, false);
            if (result == Transfer::Complete) {
                return open_message(peer, packet, request) && request[0] == Join;
            }
            return result != Transfer::Failed;
        }
        case Phase::Rejection:
            return transfer_once(peer.socket, packet.data(), packet.size(), offset, true) == Transfer::Waiting;
        }
        return false;
    }

    void reject(Message reason) {
        packet = seal_message(peer, Payload{reason});
        phase = Phase::Rejection;
        offset = 0;
    }

    Peer peer;
    std::array<uint8_t, sizeof kProtocol + kNonceSize> challenge{};
    std::array<uint8_t, kNonceSize> nonce{};
    Packet packet{};
    const Clock::time_point deadline = Clock::now() + kIoTimeout;
    Phase phase = Phase::Challenge;
    size_t offset = 0;
};

bool send_message(Peer& peer, const Payload& payload, const std::atomic<bool>& cancelled) {
    Packet packet = seal_message(peer, payload);
    return transfer(peer.socket, packet.data(), packet.size(), true, cancelled, kIoTimeout);
}

bool receive_message(Peer& peer, Payload& payload, const std::atomic<bool>& cancelled, Clock::duration timeout = kIoTimeout) {
    Packet packet{};
    return transfer(peer.socket, packet.data(), packet.size(), false, cancelled, timeout) && open_message(peer, packet, payload);
}

void write_port(uint16_t port, uint8_t* bytes) {
    bytes[0] = static_cast<uint8_t>(port >> 8);
    bytes[1] = static_cast<uint8_t>(port);
}

uint16_t read_port(const uint8_t* bytes) {
    return static_cast<uint16_t>((bytes[0] << 8) | bytes[1]);
}

void write_build(uint64_t build, uint8_t* bytes) {
    for (int i = 0; i < 8; ++i) {
        bytes[i] = static_cast<uint8_t>(build >> (56 - 8 * i));
    }
}

uint64_t read_build(const uint8_t* bytes) {
    uint64_t build = 0;
    for (int i = 0; i < 8; ++i) {
        build = (build << 8) | bytes[i];
    }
    return build;
}

uint64_t build_id(std::string_view build) {
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : build) {
        hash = (hash ^ c) * 1099511628211ull;
    }
    return hash;
}

Payload encode_roster(Message type, const std::vector<Endpoint>& room, size_t slot, MatchSettings match) {
    Payload payload{type, static_cast<uint8_t>(room.size()), static_cast<uint8_t>(slot),
                    static_cast<uint8_t>(match.input_delay), match.language, static_cast<uint8_t>(match.pal60)};
    uint8_t* bytes = payload.data() + kRosterHeaderSize;
    for (const Endpoint& player : room) {
        std::memcpy(bytes, &player.address.sin_addr.s_addr, 4);
        write_port(ntohs(player.address.sin_port), bytes + 4);
        bytes += kEndpointSize;
    }
    return payload;
}

bool decode_roster(const Payload& payload, const Endpoint& local, const Endpoint& host, std::vector<Endpoint>& room) {
    size_t count = payload[1];
    size_t slot = payload[2];
    if (count < 2 || count > kMaxPlayers || slot == 0 || slot >= count || payload[3] < kMinInputDelay || payload[3] > kMaxInputDelay ||
        payload[4] >= kMatchLanguages.size() || payload[5] > 1) {
        return false;
    }
    room.clear();
    const uint8_t* bytes = payload.data() + kRosterHeaderSize;
    for (size_t player = 0; player < count; ++player, bytes += kEndpointSize) {
        Endpoint entry;
        entry.address.sin_family = AF_INET;
        std::memcpy(&entry.address.sin_addr.s_addr, bytes, 4);
        entry.address.sin_port = htons(read_port(bytes + 4));
        if (!valid_ip(entry.address.sin_addr) || !entry.address.sin_port ||
            std::any_of(room.begin(), room.end(), [&](const Endpoint& other) { return same_endpoint(entry, other); })) {
            return false;
        }
        room.push_back(entry);
    }
    return same_endpoint(room.front(), host) && same_endpoint(room[slot], local);
}

std::vector<Endpoint> roster(const Endpoint& host, const std::vector<Peer>& peers) {
    std::vector<Endpoint> result{host};
    for (const Peer& peer : peers) {
        result.push_back(peer.endpoint);
    }
    return result;
}

std::vector<std::string> player_names(const std::vector<Endpoint>& room) {
    std::vector<std::string> names;
    for (const Endpoint& player : room) {
        names.push_back(address_text(player));
    }
    return names;
}

Launch launch_info(const std::vector<Endpoint>& room, uint32_t slot, const Key& key, MatchSettings match) {
    Launch launch;
    launch.slot = slot;
    launch.match = match;
    launch.local_ipv4 = ipv4(room[slot]);
    Key secret{};
    constexpr uint8_t label[] = "WP LAN game secret v1";
    crypto::keyed_hash(key.data(), label, sizeof label - 1, secret.data(), secret.size());
    launch.secret = hex(secret);
    crypto::wipe(secret.data(), secret.size());
    for (const Endpoint& player : room) {
        if (!launch.addresses.empty()) {
            launch.addresses += ',';
        }
        launch.addresses += address_text(player);
    }
    return launch;
}

Snapshot error(Error code) {
    Snapshot result;
    result.status = Status::Error;
    result.error = code;
    return result;
}

bool finish_match(std::vector<Peer>& peers, const std::vector<Endpoint>& room, MatchSettings match, const std::atomic<bool>& cancelled) {
    for (size_t i = 0; i < peers.size(); ++i) {
        if (!send_message(peers[i], encode_roster(Prepare, room, i + 1, match), cancelled)) {
            return false;
        }
    }
    for (Peer& peer : peers) {
        Payload response{};
        if (!receive_message(peer, response, cancelled) || response[0] != Acknowledge) {
            return false;
        }
    }
    for (Peer& peer : peers) {
        if (!send_message(peer, Payload{Start}, cancelled)) {
            return false;
        }
    }
    return true;
}

}

std::vector<std::string> local_addresses() {
    Network network;
    if (!network.ready) {
        return {};
    }
    std::vector<std::string> addresses;
    auto collect = [&](const sockaddr* address) {
        if (!address || address->sa_family != AF_INET) {
            return;
        }
        Endpoint value{*reinterpret_cast<const sockaddr_in*>(address)};
        if (valid_ip(value.address.sin_addr)) {
            std::string ip = ipv4(value);
            if (!ip.empty() && std::find(addresses.begin(), addresses.end(), ip) == addresses.end()) {
                addresses.push_back(std::move(ip));
            }
        }
    };
#ifdef _WIN32
    ULONG size = 15000;
    constexpr ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    for (int attempt = 0; attempt < 3; ++attempt) {
        std::vector<std::max_align_t> buffer((size + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
        auto* first = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        ULONG result = GetAdaptersAddresses(AF_INET, flags, nullptr, first, &size);
        if (result == ERROR_BUFFER_OVERFLOW) {
            continue;
        }
        if (result == NO_ERROR) {
            for (auto* adapter = first; adapter; adapter = adapter->Next) {
                if (adapter->OperStatus != IfOperStatusUp) {
                    continue;
                }
                for (auto* unicast = adapter->FirstUnicastAddress; unicast; unicast = unicast->Next) {
                    collect(unicast->Address.lpSockaddr);
                }
            }
        }
        break;
    }
#else
    ifaddrs* first = nullptr;
    if (getifaddrs(&first) == 0) {
        for (auto* adapter = first; adapter; adapter = adapter->ifa_next) {
            if (adapter->ifa_flags & IFF_UP) {
                collect(adapter->ifa_addr);
            }
        }
        freeifaddrs(first);
    }
#endif
    auto rank = [](const std::string& ip) {
        unsigned a = 0;
        unsigned b = 0;
        std::sscanf(ip.c_str(), "%u.%u", &a, &b);
        if (a == 192 && b == 168) {
            return 0;
        }
        if (a == 10 || (a == 172 && b >= 16 && b <= 31)) {
            return 1;
        }
        if ((a == 100 && b >= 64 && b <= 127) || a == 25 || a == 26) {
            return 2;
        }
        if (a == 127) {
            return 5;
        }
        if (a == 169 && b == 254) {
            return 4;
        }
        return 3;
    };
    std::stable_sort(addresses.begin(), addresses.end(), [&](const std::string& x, const std::string& y) { return rank(x) < rank(y); });
    return addresses;
}

Lobby::~Lobby() {
    cancel();
}

void Lobby::host(std::string ipv4, uint16_t port, std::string_view build, MatchSettings match) {
    cancel();
    publish(Snapshot{Status::Connecting, {}, {}, {}, {}});
    match.input_delay = std::clamp(match.input_delay, kMinInputDelay, kMaxInputDelay);
    if (match.language >= kMatchLanguages.size()) {
        match.language = 0;
    }
    worker_ = std::thread(&Lobby::host_worker, this, std::move(ipv4), port, build_id(build), match);
}

void Lobby::join(std::string invite, uint16_t local_udp_port, std::string_view build) {
    cancel();
    publish(Snapshot{Status::Connecting, {}, {}, {}, {}});
    worker_ = std::thread(&Lobby::join_worker, this, std::move(invite), local_udp_port, build_id(build));
}

void Lobby::start_match() {
    start_requested_ = true;
}

void Lobby::cancel() {
    cancelled_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
    start_requested_ = false;
    cancelled_ = false;
    publish(Snapshot{});
}

Snapshot Lobby::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_;
}

void Lobby::publish(Snapshot snapshot) {
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_ = std::move(snapshot);
}

void Lobby::host_worker(std::string ip, uint16_t port, uint64_t build, MatchSettings match) {
    Network network;
    Endpoint local;
    if (!network.ready || !endpoint(ip, port, local)) {
        publish(error(Error::InvalidAddress));
        return;
    }
    Socket listener = listen_at(local);
    if (!listener) {
        publish(error(Error::CannotOpen));
        return;
    }
    Key room_key{};
    if (!crypto::random_bytes(room_key.data(), room_key.size())) {
        publish(error(Error::NoRandom));
        return;
    }
    std::string invite = std::string(kInvitePrefix) + address_text(local) + '-' + hex(room_key);
    std::vector<Peer> peers;
    std::list<PendingPeer> pending_peers;
    auto room = roster(local, peers);
    publish(Snapshot{Status::Waiting, invite, player_names(room), {}, {}});
    const auto expires = Clock::now() + kRoomTimeout;
    while (!cancelled_ && Clock::now() < expires) {
        size_t previous = peers.size();
        peers.erase(std::remove_if(peers.begin(), peers.end(), [](Peer& peer) { return poll(peer.socket, false, 0ms) != 0; }), peers.end());
        bool changed = peers.size() != previous;
        if (start_requested_.exchange(false) && !peers.empty()) {
            listener.close();
            pending_peers.clear();
            room = roster(local, peers);
            publish(Snapshot{Status::Starting, {}, player_names(room), {}, {}});
            if (finish_match(peers, room, match, cancelled_)) {
                publish(Snapshot{Status::Ready, {}, player_names(room), {}, launch_info(room, 0, room_key, match)});
            } else if (!cancelled_) {
                publish(error(Error::PlayerLeft));
            }
            crypto::wipe(room_key.data(), room_key.size());
            return;
        }
        int listening = poll(listener, false, 30ms);
        if (listening < 0) {
            publish(error(Error::ConnectionClosed));
            crypto::wipe(room_key.data(), room_key.size());
            return;
        }
        if (listening > 0) {
            Peer peer;
            SocketLength size = sizeof peer.endpoint.address;
            peer.socket = Socket(accept(listener.fd, reinterpret_cast<sockaddr*>(&peer.endpoint.address), &size));
            if (peer.socket && pending_peers.size() < kMaxPendingPeers && nonblocking(peer.socket)) {
                auto& joining = pending_peers.emplace_back(std::move(peer));
                if (!crypto::random_bytes(joining.challenge.data() + sizeof kProtocol, kNonceSize)) {
                    pending_peers.pop_back();
                }
            }
        }
        for (auto it = pending_peers.begin(); it != pending_peers.end();) {
            Payload request{};
            if (!it->advance(room_key, request)) {
                it = pending_peers.erase(it);
                continue;
            }
            if (request[0] != Join) {
                ++it;
                continue;
            }
            const uint16_t game_port = read_port(request.data() + 1);
            if (game_port == 0) {
                it = pending_peers.erase(it);
                continue;
            }
            Peer& peer = it->peer;
            peer.endpoint.address.sin_port = htons(game_port);
            if (read_build(request.data() + 3) != build) {
                it->reject(Mismatch);
            } else if (peers.size() >= kMaxPlayers - 1) {
                it->reject(Full);
            } else if (same_endpoint(local, peer.endpoint) ||
                       std::any_of(peers.begin(), peers.end(), [&](const Peer& entry) { return same_endpoint(entry.endpoint, peer.endpoint); })) {
                it->reject(Duplicate);
            } else {
                peers.push_back(std::move(peer));
                it = pending_peers.erase(it);
                changed = true;
                continue;
            }
            ++it;
        }
        if (changed && !cancelled_) {
            bool removed;
            do {
                removed = false;
                room = roster(local, peers);
                for (size_t i = 0; i < peers.size(); ++i) {
                    if (!send_message(peers[i], encode_roster(Roster, room, i + 1, match), cancelled_)) {
                        peers.erase(peers.begin() + i);
                        removed = true;
                        break;
                    }
                }
            } while (removed && !cancelled_);
            publish(Snapshot{Status::Waiting, invite, player_names(room), {}, {}});
        }
    }
    crypto::wipe(room_key.data(), room_key.size());
    if (!cancelled_) {
        for (Peer& peer : peers) {
            send_message(peer, Payload{Closed}, cancelled_);
        }
        publish(error(Error::HostExpired));
    }
}

void Lobby::join_worker(std::string invite, uint16_t local_udp_port, uint64_t build) {
    Network network;
    Endpoint host;
    Key room_key{};
    if (!network.ready || !parse_invite(invite, host, room_key)) {
        publish(error(Error::InvalidInvite));
        return;
    }
    crypto::wipe(invite.data(), invite.size());
    Peer peer;
    peer.socket = connect_to(host, cancelled_);
    Endpoint local;
    if (!peer.socket || !read_address(peer.socket, local) || !join_handshake(peer.socket, room_key, peer.channel, cancelled_)) {
        crypto::wipe(room_key.data(), room_key.size());
        publish(error(Error::Unreachable));
        return;
    }
    const uint16_t port = local_udp_port == 0 ? ntohs(host.address.sin_port) : local_udp_port;
    local.address.sin_port = htons(port);
    Payload request{Join};
    write_port(port, request.data() + 1);
    write_build(build, request.data() + 3);
    if (!send_message(peer, request, cancelled_)) {
        crypto::wipe(room_key.data(), room_key.size());
        publish(error(Error::CannotJoin));
        return;
    }
    std::vector<Endpoint> room;
    Payload response{};
    auto timeout = Clock::duration(kIoTimeout);
    while (receive_message(peer, response, cancelled_, timeout)) {
        if (response[0] == Full || response[0] == Duplicate || response[0] == Closed || response[0] == Mismatch) {
            crypto::wipe(room_key.data(), room_key.size());
            if (response[0] == Mismatch) {
                publish(error(Error::VersionMismatch));
            } else if (response[0] == Full) {
                publish(error(Error::Full));
            } else if (response[0] == Duplicate) {
                publish(error(Error::DuplicatePort));
            } else {
                publish(error(Error::GuestExpired));
            }
            return;
        }
        if ((response[0] != Roster && response[0] != Prepare) || !decode_roster(response, local, host, room)) {
            break;
        }
        if (response[0] == Prepare) {
            const uint32_t slot = response[2];
            const MatchSettings match{response[3], response[4], response[5] != 0};
            publish(Snapshot{Status::Starting, {}, player_names(room), {}, {}});
            if (send_message(peer, Payload{Acknowledge}, cancelled_) && receive_message(peer, response, cancelled_, 4 * kIoTimeout) && response[0] == Start) {
                publish(Snapshot{Status::Ready, {}, player_names(room), {}, launch_info(room, slot, room_key, match)});
                crypto::wipe(room_key.data(), room_key.size());
                return;
            }
            break;
        }
        publish(Snapshot{Status::Waiting, {}, player_names(room), {}, {}});
        timeout = kRoomTimeout + kIoTimeout;
    }
    crypto::wipe(room_key.data(), room_key.size());
    if (!cancelled_) {
        publish(error(Error::RoomGone));
    }
}

}
