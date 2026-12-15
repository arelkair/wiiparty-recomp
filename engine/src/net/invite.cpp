#include "wp/invite.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "wp/crypto.h"

namespace wp::invite {

namespace {

constexpr char kAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
constexpr char kPrefix[] = "WPI1";
constexpr size_t kPayload = 41;
constexpr size_t kCheck = 4;
constexpr size_t kTotal = kPayload + kCheck;
constexpr const char* kLanguages[] = {"en", "de", "fr", "es", "it", "nl"};

void checksum(const uint8_t* payload, uint8_t out[kCheck]) {
    uint8_t key[crypto::kKeySize] = {};
    const char label[] = "wpnp invite check";
    std::memcpy(key, label, sizeof label - 1);
    crypto::keyed_hash(key, payload, kPayload, out, kCheck);
}

void set_variable(const char* name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}

std::string hex(const uint8_t* data, size_t size) {
    std::string out;
    char pair[3];
    for (size_t i = 0; i < size; i++) {
        std::snprintf(pair, sizeof pair, "%02x", data[i]);
        out += pair;
    }
    return out;
}

int language_index(const char* name) {
    for (int i = 0; i < 6; i++) {
        if (std::strcmp(name, kLanguages[i]) == 0) {
            return i;
        }
    }
    return -1;
}

bool parse_endpoint(const std::string& text, uint8_t address[4], uint16_t& port) {
    unsigned a, b, c, d, p;
    char extra;
    if (std::sscanf(text.c_str(), "%u.%u.%u.%u:%u%c", &a, &b, &c, &d, &p, &extra) != 5) {
        return false;
    }
    if (a > 255 || b > 255 || c > 255 || d > 255 || p == 0 || p > 65535) {
        return false;
    }
    address[0] = static_cast<uint8_t>(a);
    address[1] = static_cast<uint8_t>(b);
    address[2] = static_cast<uint8_t>(c);
    address[3] = static_cast<uint8_t>(d);
    port = static_cast<uint16_t>(p);
    return true;
}

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

}

std::string encode(const Invite& invite) {
    uint8_t data[kTotal];
    data[0] = static_cast<uint8_t>(invite.kind);
    std::memcpy(data + 1, invite.address, 4);
    data[5] = static_cast<uint8_t>(invite.port >> 8);
    data[6] = static_cast<uint8_t>(invite.port);
    data[7] = invite.language;
    data[8] = invite.pal60;
    std::memcpy(data + 9, invite.secret, 32);
    checksum(data, data + kPayload);
    std::string symbols;
    uint32_t buffer = 0;
    int bits = 0;
    for (size_t i = 0; i < kTotal; i++) {
        buffer = (buffer << 8) | data[i];
        bits += 8;
        while (bits >= 5) {
            symbols += kAlphabet[(buffer >> (bits - 5)) & 31];
            bits -= 5;
        }
        buffer &= (1u << bits) - 1;
    }
    std::string out = kPrefix;
    for (size_t i = 0; i < symbols.size(); i++) {
        if (i % 6 == 0) {
            out += '-';
        }
        out += symbols[i];
    }
    return out;
}

bool decode(const std::string& text, Invite& invite) {
    size_t at = 0;
    while (at < text.size() && is_space(text[at])) {
        at++;
    }
    if (text.compare(at, 4, kPrefix) != 0 && text.compare(at, 4, "wpi1") != 0) {
        return false;
    }
    at += 4;
    std::string symbols;
    for (; at < text.size(); at++) {
        char c = text[at];
        if (c == '-' || is_space(c)) {
            continue;
        }
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
        if (c == 'O') {
            c = '0';
        } else if (c == 'I' || c == 'L') {
            c = '1';
        }
        const char* found = c ? std::strchr(kAlphabet, c) : nullptr;
        if (!found) {
            return false;
        }
        symbols += static_cast<char>(found - kAlphabet);
    }
    if (symbols.size() != (kTotal * 8) / 5) {
        return false;
    }
    uint8_t data[kTotal];
    size_t count = 0;
    uint32_t buffer = 0;
    int bits = 0;
    for (char symbol : symbols) {
        buffer = (buffer << 5) | static_cast<uint32_t>(symbol);
        bits += 5;
        if (bits >= 8) {
            if (count < kTotal) {
                data[count++] = static_cast<uint8_t>(buffer >> (bits - 8));
            }
            bits -= 8;
            buffer &= (1u << bits) - 1;
        }
    }
    if (count != kTotal || buffer != 0) {
        return false;
    }
    uint8_t expected[kCheck];
    checksum(data, expected);
    if (std::memcmp(expected, data + kPayload, kCheck) != 0 || (data[0] != static_cast<uint8_t>(Kind::Direct) && data[0] != static_cast<uint8_t>(Kind::Room))) {
        return false;
    }
    Invite parsed;
    parsed.kind = static_cast<Kind>(data[0]);
    std::memcpy(parsed.address, data + 1, 4);
    parsed.port = static_cast<uint16_t>((data[5] << 8) | data[6]);
    parsed.language = data[7];
    parsed.pal60 = data[8];
    std::memcpy(parsed.secret, data + 9, 32);
    if (parsed.port == 0 || parsed.language > 5 || parsed.pal60 > 1) {
        return false;
    }
    invite = parsed;
    return true;
}

int apply_environment(std::string& message) {
    const char* join = std::getenv("WP_NET_INVITE");
    const char* host = std::getenv("WP_NET_HOST");
    if (!join && !host) {
        return 0;
    }
    if (join && host) {
        message = "net: WP_NET_INVITE and WP_NET_HOST cannot be used together";
        return -1;
    }
    if (std::getenv("WP_NET_ADDRS")) {
        message = "net: WP_NET_ADDRS cannot be combined with WP_NET_INVITE or WP_NET_HOST";
        return -1;
    }
    Invite invite;
    char address[48];
    if (join) {
        if (!decode(join, invite)) {
            message = "net: the invitation code is not valid (check that it was copied completely)";
            return -1;
        }
        if (invite.kind != Kind::Direct) {
            message = "net: this code is for a launcher room; join it from the Multiplayer page of the launcher";
            return -1;
        }
        std::snprintf(address, sizeof address, "%u.%u.%u.%u:%u,0.0.0.0:0", invite.address[0], invite.address[1], invite.address[2], invite.address[3], invite.port);
        set_variable("WP_NET_ADDRS", address);
        set_variable("WP_NET_SLOT", "1");
        set_variable("WP_NET_SECRET", hex(invite.secret, sizeof invite.secret));
        set_variable("WP_NET_LANGUAGE", kLanguages[invite.language]);
        set_variable("WP_NET_PAL60", invite.pal60 ? "1" : "0");
        return 1;
    }
    if (!parse_endpoint(host, invite.address, invite.port)) {
        message = "net: WP_NET_HOST must be the address and port other players can reach, as a.b.c.d:port";
        return -1;
    }
    const char* language = std::getenv("WP_NET_LANGUAGE");
    int index = language ? language_index(language) : 0;
    if (index < 0) {
        message = "net: WP_NET_LANGUAGE must be one of en, de, fr, es, it, nl";
        return -1;
    }
    const char* pal = std::getenv("WP_NET_PAL60");
    invite.language = static_cast<uint8_t>(index);
    invite.pal60 = (!pal || std::atoi(pal) != 0) ? 1 : 0;
    if (!crypto::random_bytes(invite.secret, sizeof invite.secret)) {
        message = "net: the system random generator failed";
        return -1;
    }
    std::snprintf(address, sizeof address, "0.0.0.0:%u,0.0.0.0:0", invite.port);
    set_variable("WP_NET_ADDRS", address);
    set_variable("WP_NET_SLOT", "0");
    set_variable("WP_NET_SECRET", hex(invite.secret, sizeof invite.secret));
    set_variable("WP_NET_LANGUAGE", kLanguages[invite.language]);
    set_variable("WP_NET_PAL60", invite.pal60 ? "1" : "0");
    message = encode(invite);
    return 2;
}

}
