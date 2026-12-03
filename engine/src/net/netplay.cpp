#include "wp/netplay.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#ifdef WP_SDL_PLATFORM
#include <SDL3/SDL.h>
#endif

#include "wp/build_info.h"
#include "wp/crypto.h"
#include "wp/determinism.h"
#include "wp/log.h"
#include "wp/online_profile.h"
#include "wp/vclock.h"

namespace wp::netplay {

namespace {

#ifdef _WIN32
using SocketHandle = SOCKET;
constexpr SocketHandle kNoSocket = INVALID_SOCKET;
#else
using SocketHandle = int;
constexpr SocketHandle kNoSocket = -1;
#endif

using Clock = std::chrono::steady_clock;

constexpr uint32_t kMagic = 0x504E5057;
constexpr uint8_t kVersion = 2;
constexpr uint8_t kHello = 1;
constexpr uint8_t kInput = 2;
constexpr size_t kHeaderSize = 8;
constexpr size_t kMaxFrames = 16;
constexpr size_t kHelloSize = 93;
constexpr size_t kMaxPacket = 512;
constexpr uint32_t kPacketsPerSecond = 3000;
constexpr size_t kMaxHashes = 2;
constexpr uint32_t kWindow = 256;
constexpr uint32_t kHashEvery = 120;
constexpr size_t kMaxPlayers = 4;
constexpr auto kHelloEvery = std::chrono::milliseconds(100);
constexpr auto kInputEvery = std::chrono::milliseconds(4);
constexpr auto kHandshakeTimeout = std::chrono::seconds(120);
constexpr auto kPeerTimeout = std::chrono::seconds(30);

struct Peer {
    sockaddr_in address{};
    bool has_keys = false;
    uint8_t public_key[crypto::kKeySize] = {};
    uint8_t nonce[16] = {};
    crypto::Channel channel;
    int64_t window_second = 0;
    uint32_t window_count = 0;
    uint32_t rejected = 0;
    bool seen = false;
    bool saw_us = false;
    uint32_t have_until = 0;
    uint32_t acked = 0;
    uint32_t verified_until = 0;
    std::map<uint32_t, frame_input::Packed> inputs;
    std::map<uint32_t, uint64_t> hashes;
};

struct Delayed {
    Clock::time_point due;
    sockaddr_in address{};
    std::vector<uint8_t> packet;
};

struct State {
    std::mutex lock;
    int loss_percent = 0;
    int latency_ms = 0;
    int jitter_ms = 0;
    std::vector<Delayed> delayed;
    std::mt19937 random{12345};
    bool configured = false;
    std::atomic<bool> active{false};
    std::atomic<bool> running{false};
    uint32_t slot = 0;
    uint32_t players = 2;
    uint32_t delay = 0;
    uint64_t fingerprint = 0;
    uint8_t room_key[crypto::kKeySize] = {};
    uint8_t hello_key[crypto::kKeySize] = {};
    uint8_t secret_key[crypto::kKeySize] = {};
    uint8_t public_key[crypto::kKeySize] = {};
    uint8_t nonce[16] = {};
    SocketHandle socket = kNoSocket;
    Peer peers[kMaxPlayers];
    std::map<uint32_t, frame_input::Packed> sent;
    std::map<uint32_t, uint64_t> local_hashes;
    uint32_t verified = 0;
    std::thread thread;
};

State& state() {
    static State value;
    return value;
}

uint64_t fnv(const char* text) {
    uint64_t hash = 0xCBF29CE484222325ull;
    for (; *text; text++) {
        hash ^= static_cast<uint8_t>(*text);
        hash *= 0x100000001B3ull;
    }
    return hash;
}

[[noreturn]] void stop(int code, const char* format, ...) {
    char message[256];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(message, sizeof message, format, arguments);
    va_end(arguments);
    log::write("net", "%s", message);
    std::fprintf(stderr, "%s\n", message);
    std::fflush(stderr);
    if (std::getenv("WP_NET_SHOW_ERRORS") && !std::getenv("WP_HEADLESS")) {
#ifdef _WIN32
        MessageBoxA(nullptr, message, "Wii Party Recomp LAN match", MB_OK | MB_ICONERROR);
#elif defined(WP_SDL_PLATFORM)
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Wii Party Recomp LAN match", message, nullptr);
#endif
    }
    std::_Exit(code);
}

void put8(std::vector<uint8_t>& out, uint8_t value) {
    out.push_back(value);
}

void put32(std::vector<uint8_t>& out, uint32_t value) {
    for (int i = 0; i < 4; i++) {
        out.push_back(static_cast<uint8_t>(value >> (8 * i)));
    }
}

void put64(std::vector<uint8_t>& out, uint64_t value) {
    for (int i = 0; i < 8; i++) {
        out.push_back(static_cast<uint8_t>(value >> (8 * i)));
    }
}

struct Reader {
    const uint8_t* data;
    size_t size;
    size_t at = 0;
    bool ok = true;

    uint8_t get8() {
        if (at + 1 > size) {
            ok = false;
            return 0;
        }
        return data[at++];
    }
    uint32_t get32() {
        if (at + 4 > size) {
            ok = false;
            return 0;
        }
        uint32_t value = 0;
        for (int i = 0; i < 4; i++) {
            value |= static_cast<uint32_t>(data[at + i]) << (8 * i);
        }
        at += 4;
        return value;
    }
    uint64_t get64() {
        if (at + 8 > size) {
            ok = false;
            return 0;
        }
        uint64_t value = 0;
        for (int i = 0; i < 8; i++) {
            value |= static_cast<uint64_t>(data[at + i]) << (8 * i);
        }
        at += 8;
        return value;
    }
    bool get(uint8_t* out, size_t count) {
        if (at + count > size) {
            ok = false;
            return false;
        }
        std::memcpy(out, data + at, count);
        at += count;
        return true;
    }
};

void header(std::vector<uint8_t>& out, uint8_t type) {
    State& s = state();
    put32(out, kMagic);
    put8(out, kVersion);
    put8(out, type);
    put8(out, static_cast<uint8_t>(s.slot));
    put8(out, static_cast<uint8_t>(s.players));
}

void send_to(const Peer& peer, const std::vector<uint8_t>& packet) {
    State& s = state();
    if (s.loss_percent > 0 && static_cast<int>(s.random() % 100) < s.loss_percent) {
        return;
    }
    if (s.latency_ms > 0 || s.jitter_ms > 0) {
        Delayed item;
        item.due = Clock::now() + std::chrono::milliseconds(s.latency_ms + (s.jitter_ms > 0 ? static_cast<int>(s.random() % (s.jitter_ms + 1)) : 0));
        item.address = peer.address;
        item.packet = packet;
        s.delayed.push_back(std::move(item));
        return;
    }
    sendto(s.socket, reinterpret_cast<const char*>(packet.data()), static_cast<int>(packet.size()), 0, reinterpret_cast<const sockaddr*>(&peer.address), sizeof peer.address);
}

bool same_address(const sockaddr_in& a, const sockaddr_in& b) {
    return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
}

bool address_known(const Peer& peer) {
    return peer.address.sin_port != 0;
}

void check_hashes(State& s) {
    for (uint32_t p = 0; p < s.players; p++) {
        if (p == s.slot) {
            continue;
        }
        Peer& peer = s.peers[p];
        for (auto it = peer.hashes.begin(); it != peer.hashes.end();) {
            auto local = s.local_hashes.find(it->first);
            if (local == s.local_hashes.end()) {
                ++it;
                continue;
            }
            if (local->second != it->second) {
                stop(3, "netplay: the games diverged at frame %u (slot %u hash %016llx, slot %u hash %016llx)", it->first, s.slot,
                     static_cast<unsigned long long>(local->second), p, static_cast<unsigned long long>(it->second));
            }
            s.verified++;
            peer.verified_until = std::max(peer.verified_until, it->first);
            if (s.verified == 1 || s.verified % 10 == 0) {
                log::write("net", "state hash agrees with slot %u at frame %u (%u checks)", p, it->first, s.verified);
            }
            it = peer.hashes.erase(it);
        }
    }
    while (s.local_hashes.size() > 32) {
        s.local_hashes.erase(s.local_hashes.begin());
    }
}

bool derive_pair(State& s, uint32_t slot, Peer& peer, const uint8_t* pub, const uint8_t* nonce) {
    uint8_t shared[crypto::kKeySize];
    if (!crypto::exchange(s.secret_key, pub, shared)) {
        return false;
    }
    bool mine_first = s.slot < slot;
    const uint8_t* first_pub = mine_first ? s.public_key : pub;
    const uint8_t* first_nonce = mine_first ? s.nonce : nonce;
    const uint8_t* second_pub = mine_first ? pub : s.public_key;
    const uint8_t* second_nonce = mine_first ? nonce : s.nonce;
    std::vector<uint8_t> data;
    const char label[] = "wpnp v2 pair key";
    data.insert(data.end(), label, label + sizeof label - 1);
    put8(data, static_cast<uint8_t>(std::min(s.slot, slot)));
    put8(data, static_cast<uint8_t>(std::max(s.slot, slot)));
    data.insert(data.end(), first_pub, first_pub + crypto::kKeySize);
    data.insert(data.end(), first_nonce, first_nonce + 16);
    data.insert(data.end(), second_pub, second_pub + crypto::kKeySize);
    data.insert(data.end(), second_nonce, second_nonce + 16);
    data.insert(data.end(), shared, shared + crypto::kKeySize);
    crypto::Channel fresh;
    crypto::keyed_hash(s.room_key, data.data(), data.size(), fresh.key, crypto::kKeySize);
    fresh.send_id = static_cast<uint8_t>(s.slot);
    fresh.ready = true;
    peer.channel = fresh;
    std::memcpy(peer.public_key, pub, crypto::kKeySize);
    std::memcpy(peer.nonce, nonce, 16);
    peer.has_keys = true;
    crypto::wipe(shared, sizeof shared);
    crypto::wipe(data.data(), data.size());
    crypto::wipe(fresh.key, sizeof fresh.key);
    return true;
}

void handle(State& s, const uint8_t* data, size_t size, const sockaddr_in& from) {
    if (size < kHeaderSize || size > kMaxPacket) {
        return;
    }
    Reader r{data, size};
    if (r.get32() != kMagic || r.get8() != kVersion) {
        return;
    }
    uint8_t type = r.get8();
    uint8_t slot = r.get8();
    uint8_t players = r.get8();
    if (!r.ok || slot >= s.players || slot == s.slot || players != s.players) {
        return;
    }
    Peer& peer = s.peers[slot];
    bool learn = !address_known(peer);
    if (learn) {
        uint8_t expected[16];
        if (type != kHello || size != kHelloSize) {
            return;
        }
        crypto::keyed_hash(s.hello_key, data, size - 16, expected, 16);
        if (!crypto::equal16(expected, data + size - 16)) {
            return;
        }
        peer.address = from;
        log::write("net", "slot %u joined the room", slot);
    } else if (!same_address(from, peer.address)) {
        return;
    }
    int64_t second = std::chrono::duration_cast<std::chrono::seconds>(Clock::now().time_since_epoch()).count();
    if (second != peer.window_second) {
        peer.window_second = second;
        peer.window_count = 0;
    }
    if (++peer.window_count > kPacketsPerSecond) {
        return;
    }
    if (type == kHello) {
        if (size != kHelloSize) {
            return;
        }
        uint8_t expected[16];
        crypto::keyed_hash(s.hello_key, data, size - 16, expected, 16);
        if (!crypto::equal16(expected, data + size - 16)) {
            if (peer.rejected++ < 3) {
                log::write("net", "a packet claiming to be slot %u did not pass the room check and was dropped", slot);
            }
            return;
        }
        uint8_t pub[crypto::kKeySize];
        uint8_t nonce[16];
        r.get(pub, sizeof pub);
        r.get(nonce, sizeof nonce);
        uint64_t fingerprint = r.get64();
        uint8_t flags = r.get8();
        uint8_t delay = r.get8();
        uint8_t language = r.get8();
        uint8_t pal60 = r.get8();
        uint8_t widescreen = r.get8();
        uint64_t disc = r.get64();
        if (!r.ok) {
            return;
        }
        const online::Profile& mine = online::profile();
        if (fingerprint != s.fingerprint || delay != s.delay) {
            stop(2, "netplay: slot %u runs a different build or input delay", slot);
        }
        if (language != mine.language) {
            stop(2, "netplay: slot %u uses the language %s and this instance %s", slot, online::language_name(language), online::language_name(mine.language));
        }
        if (pal60 != mine.pal60 || widescreen != mine.widescreen) {
            stop(2, "netplay: slot %u uses a different video mode (pal60 %u, widescreen %u)", slot, pal60, widescreen);
        }
        if (disc != mine.disc) {
            stop(2, "netplay: slot %u has a different disc version or different disc files", slot);
        }
        bool changed = !peer.has_keys || (!s.active && (std::memcmp(pub, peer.public_key, sizeof pub) != 0 || std::memcmp(nonce, peer.nonce, sizeof nonce) != 0));
        if (changed && !derive_pair(s, slot, peer, pub, nonce)) {
            return;
        }
        if (!peer.has_keys) {
            return;
        }
        peer.seen = true;
        if ((flags & 1) && std::memcmp(pub, peer.public_key, sizeof pub) == 0) {
            peer.saw_us = true;
        }
        return;
    }
    if (type != kInput || !peer.has_keys) {
        return;
    }
    uint8_t plain[kMaxPacket];
    size_t plain_size = 0;
    if (!crypto::open(peer.channel, slot, data, kHeaderSize, data + kHeaderSize, size - kHeaderSize, plain, plain_size)) {
        if (peer.rejected++ < 3) {
            log::write("net", "a packet from slot %u failed its authentication or was a repeat and was dropped", slot);
        }
        return;
    }
    Reader body{plain, plain_size};
    uint32_t ack = body.get32();
    uint32_t first = body.get32();
    uint8_t count = body.get8();
    if (!body.ok || count > kMaxFrames) {
        return;
    }
    std::vector<frame_input::Packed> frames(count);
    for (uint8_t i = 0; i < count; i++) {
        if (!body.get(frames[i].bytes, frame_input::kPackedSize)) {
            return;
        }
    }
    uint8_t hash_count = body.get8();
    if (!body.ok || hash_count > kMaxHashes) {
        return;
    }
    uint32_t hash_frames[kMaxHashes];
    uint64_t hash_values[kMaxHashes];
    for (uint8_t i = 0; i < hash_count; i++) {
        hash_frames[i] = body.get32();
        hash_values[i] = body.get64();
    }
    if (!body.ok) {
        return;
    }
    peer.seen = true;
    peer.saw_us = true;
    peer.acked = std::max(peer.acked, ack);
    for (uint8_t i = 0; i < count; i++) {
        uint32_t frame = first + i;
        if (frame <= peer.have_until || frame > peer.have_until + kWindow) {
            continue;
        }
        frames[i].bytes[14] |= 0x80;
        peer.inputs[frame] = frames[i];
    }
    while (peer.inputs.count(peer.have_until + 1)) {
        peer.have_until++;
    }
    while (peer.inputs.size() > 512) {
        peer.inputs.erase(peer.inputs.begin());
    }
    for (uint8_t i = 0; i < hash_count; i++) {
        if (hash_frames[i] > peer.verified_until) {
            peer.hashes[hash_frames[i]] = hash_values[i];
        }
    }
    while (peer.hashes.size() > 32) {
        peer.hashes.erase(peer.hashes.begin());
    }
    check_hashes(s);
}

void send_hello(State& s) {
    for (uint32_t p = 0; p < s.players; p++) {
        if (p == s.slot || !address_known(s.peers[p])) {
            continue;
        }
        std::vector<uint8_t> packet;
        header(packet, kHello);
        packet.insert(packet.end(), s.public_key, s.public_key + crypto::kKeySize);
        packet.insert(packet.end(), s.nonce, s.nonce + 16);
        put64(packet, s.fingerprint);
        put8(packet, s.peers[p].seen ? 1 : 0);
        put8(packet, static_cast<uint8_t>(s.delay));
        const online::Profile& mine = online::profile();
        put8(packet, mine.language);
        put8(packet, mine.pal60);
        put8(packet, mine.widescreen);
        put64(packet, mine.disc);
        uint8_t mac[16];
        crypto::keyed_hash(s.hello_key, packet.data(), packet.size(), mac, 16);
        packet.insert(packet.end(), mac, mac + 16);
        send_to(s.peers[p], packet);
    }
}

void send_inputs(State& s) {
    uint32_t minimum_ack = UINT32_MAX;
    for (uint32_t p = 0; p < s.players; p++) {
        if (p == s.slot) {
            continue;
        }
        Peer& peer = s.peers[p];
        if (!peer.has_keys || !address_known(peer)) {
            continue;
        }
        minimum_ack = std::min(minimum_ack, peer.acked);
        std::vector<uint8_t> body;
        put32(body, peer.have_until);
        uint32_t first = std::max(peer.acked + 1, s.delay + 1);
        auto it = s.sent.lower_bound(first);
        uint32_t count = 0;
        for (auto scan = it; scan != s.sent.end() && count < kMaxFrames && scan->first == first + count; ++scan) {
            count++;
        }
        put32(body, first);
        put8(body, static_cast<uint8_t>(count));
        for (uint32_t i = 0; i < count; i++, ++it) {
            for (size_t b = 0; b < frame_input::kPackedSize; b++) {
                put8(body, it->second.bytes[b]);
            }
        }
        size_t hashes = std::min(kMaxHashes, s.local_hashes.size());
        put8(body, static_cast<uint8_t>(hashes));
        auto hash_it = s.local_hashes.end();
        for (size_t i = 0; i < hashes; i++) {
            --hash_it;
        }
        for (size_t i = 0; i < hashes; i++, ++hash_it) {
            put32(body, hash_it->first);
            put64(body, hash_it->second);
        }
        std::vector<uint8_t> packet;
        header(packet, kInput);
        uint8_t sealed[kMaxPacket];
        size_t sealed_size = crypto::seal(peer.channel, packet.data(), kHeaderSize, body.data(), body.size(), sealed);
        packet.insert(packet.end(), sealed, sealed + sealed_size);
        send_to(peer, packet);
    }
    if (minimum_ack != UINT32_MAX) {
        while (!s.sent.empty() && s.sent.begin()->first + 8 < minimum_ack) {
            s.sent.erase(s.sent.begin());
        }
    }
}

void run() {
    State& s = state();
    auto next_hello = Clock::now();
    auto next_input = Clock::now();
    uint8_t buffer[1500];
    while (s.running) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(s.socket, &readable);
        timeval wait{0, 2000};
        int ready = select(static_cast<int>(s.socket) + 1, &readable, nullptr, nullptr, &wait);
        if (ready > 0) {
            sockaddr_in from{};
            int length = sizeof from;
#ifdef _WIN32
            int received = recvfrom(s.socket, reinterpret_cast<char*>(buffer), sizeof buffer, 0, reinterpret_cast<sockaddr*>(&from), &length);
#else
            socklen_t from_length = sizeof from;
            int received = static_cast<int>(recvfrom(s.socket, buffer, sizeof buffer, 0, reinterpret_cast<sockaddr*>(&from), &from_length));
            (void)length;
#endif
            if (received > 0) {
                std::lock_guard<std::mutex> hold(s.lock);
                handle(s, buffer, static_cast<size_t>(received), from);
            }
        }
        auto now = Clock::now();
        std::lock_guard<std::mutex> hold(s.lock);
        for (size_t i = 0; i < s.delayed.size();) {
            if (s.delayed[i].due <= now) {
                sendto(s.socket, reinterpret_cast<const char*>(s.delayed[i].packet.data()), static_cast<int>(s.delayed[i].packet.size()), 0,
                       reinterpret_cast<const sockaddr*>(&s.delayed[i].address), sizeof s.delayed[i].address);
                s.delayed.erase(s.delayed.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                i++;
            }
        }
        if (now >= next_hello) {
            next_hello = now + kHelloEvery;
            send_hello(s);
        }
        if (s.active && now >= next_input) {
            next_input = now + kInputEvery;
            send_inputs(s);
        }
        check_hashes(s);
    }
}

bool parse_address(const std::string& text, sockaddr_in& out) {
    size_t colon = text.rfind(':');
    if (colon == std::string::npos) {
        return false;
    }
    std::string host = text.substr(0, colon);
    int port = std::atoi(text.c_str() + colon + 1);
    if (port == 0 && host == "0.0.0.0") {
        out = sockaddr_in{};
        out.sin_family = AF_INET;
        return true;
    }
    if (port <= 0 || port > 65535) {
        return false;
    }
    out = sockaddr_in{};
    out.sin_family = AF_INET;
    out.sin_port = htons(static_cast<uint16_t>(port));
    return inet_pton(AF_INET, host.c_str(), &out.sin_addr) == 1;
}

}

bool configured() {
    static const bool value = [] {
        return std::getenv("WP_NET_ADDRS") != nullptr && vclock::deterministic();
    }();
    return value;
}

bool active() {
    return state().active;
}

uint32_t slot() {
    return state().slot;
}

uint32_t players() {
    return state().players;
}

void start() {
    State& s = state();
    if (!configured() || s.running) {
        return;
    }
    const char* slot_text = std::getenv("WP_NET_SLOT");
    s.slot = slot_text ? static_cast<uint32_t>(std::atoi(slot_text)) : 0;
    s.delay = frame_input::delay();
    s.fingerprint = fnv(build_info::fingerprint());
    if (!crypto::parse_secret(std::getenv("WP_NET_SECRET"), s.room_key)) {
        stop(2, "netplay: WP_NET_SECRET must be 64 hexadecimal characters (the 32 byte secret of the room)");
    }
    const char hello_label[] = "wpnp v2 hello mac";
    crypto::keyed_hash(s.room_key, reinterpret_cast<const uint8_t*>(hello_label), sizeof hello_label - 1, s.hello_key, crypto::kKeySize);
    crypto::exchange_key_pair(s.secret_key, s.public_key);
    if (!crypto::random_bytes(s.nonce, sizeof s.nonce)) {
        stop(2, "netplay: the system random generator failed");
    }
    if (const char* text = std::getenv("WP_NET_LOSS")) {
        s.loss_percent = std::clamp(std::atoi(text), 0, 90);
    }
    if (const char* text = std::getenv("WP_NET_LATENCY_MS")) {
        s.latency_ms = std::clamp(std::atoi(text), 0, 2000);
    }
    if (const char* text = std::getenv("WP_NET_JITTER_MS")) {
        s.jitter_ms = std::clamp(std::atoi(text), 0, 2000);
    }
    s.random.seed(1000 + s.slot);
    std::vector<std::string> addresses;
    std::string list = std::getenv("WP_NET_ADDRS");
    for (size_t from = 0; from <= list.size();) {
        size_t comma = list.find(',', from);
        addresses.push_back(list.substr(from, comma == std::string::npos ? std::string::npos : comma - from));
        if (comma == std::string::npos) {
            break;
        }
        from = comma + 1;
    }
    if (addresses.size() < 2 || addresses.size() > kMaxPlayers || s.slot >= addresses.size()) {
        stop(2, "netplay: WP_NET_ADDRS must list 2 to 4 addresses and WP_NET_SLOT must be one of them");
    }
    s.players = static_cast<uint32_t>(addresses.size());
    for (uint32_t p = 0; p < s.players; p++) {
        if (!parse_address(addresses[p], s.peers[p].address)) {
            stop(2, "netplay: bad address '%s'", addresses[p].c_str());
        }
        s.peers[p].have_until = s.delay;
    }
#ifdef _WIN32
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        stop(2, "netplay: the network could not be started");
    }
#endif
    s.socket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s.socket == kNoSocket) {
        stop(2, "netplay: no socket");
    }
#ifdef _WIN32
    DWORD no_reset = FALSE;
    DWORD returned = 0;
    WSAIoctl(s.socket, _WSAIOW(IOC_VENDOR, 12), &no_reset, sizeof no_reset, nullptr, 0, &returned, nullptr, nullptr);
#endif
    sockaddr_in local = s.peers[s.slot].address;
    if (!std::getenv("WP_NET_BIND_LOCAL")) {
        local.sin_addr.s_addr = htonl(INADDR_ANY);
    }
    if (bind(s.socket, reinterpret_cast<sockaddr*>(&local), sizeof local) != 0) {
        stop(2, "netplay: cannot bind the port of slot %u", s.slot);
    }
    s.running = true;
    s.thread = std::thread(run);
    s.thread.detach();
    log::write("net", "slot %u of %u waiting for the other players", s.slot, s.players);
    auto started = Clock::now();
    while (true) {
        bool all = true;
        {
            std::lock_guard<std::mutex> hold(s.lock);
            for (uint32_t p = 0; p < s.players; p++) {
                if (p != s.slot && !(s.peers[p].seen && s.peers[p].saw_us)) {
                    all = false;
                }
            }
        }
        if (all) {
            break;
        }
        if (Clock::now() - started > kHandshakeTimeout) {
            stop(2, "netplay: the other players did not answer in two minutes");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    s.active = true;
    log::write("net", "all %u players connected, starting with an input delay of %u frames", s.players, s.delay);
}

void publish(uint64_t frame, const frame_input::Packed& input) {
    State& s = state();
    std::lock_guard<std::mutex> hold(s.lock);
    s.sent[static_cast<uint32_t>(frame)] = input;
}

void wait_remote(uint64_t frame, uint32_t channel, frame_input::Packed& out) {
    State& s = state();
    if (frame <= s.delay) {
        out = frame_input::pack(input::Sample{});
        return;
    }
    auto started = Clock::now();
    while (true) {
        {
            std::lock_guard<std::mutex> hold(s.lock);
            auto found = s.peers[channel].inputs.find(static_cast<uint32_t>(frame));
            if (found != s.peers[channel].inputs.end()) {
                out = found->second;
                return;
            }
        }
        if (Clock::now() - started > kPeerTimeout) {
            stop(4, "netplay: slot %u sent nothing for frame %llu in 30 seconds", channel, static_cast<unsigned long long>(frame));
        }
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
}

void frame_done(uint64_t frame) {
    State& s = state();
    if (!s.active || frame % kHashEvery != 0) {
        return;
    }
    uint64_t hash = determinism::state_hash();
    std::lock_guard<std::mutex> hold(s.lock);
    s.local_hashes[static_cast<uint32_t>(frame)] = hash;
    check_hashes(s);
}

}
