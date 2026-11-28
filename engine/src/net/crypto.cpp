#include "wp/crypto.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#endif

#include "monocypher.h"

namespace wp::crypto {

namespace {

constexpr uint64_t kWindowBits = 64;

void put64(uint8_t* out, uint64_t value) {
    for (int i = 0; i < 8; i++) {
        out[i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

uint64_t get64(const uint8_t* in) {
    uint64_t value = 0;
    for (int i = 0; i < 8; i++) {
        value |= static_cast<uint64_t>(in[i]) << (8 * i);
    }
    return value;
}

void make_nonce(uint8_t nonce[24], uint8_t sender_id, uint64_t counter) {
    std::memset(nonce, 0, 24);
    nonce[0] = sender_id;
    put64(nonce + 1, counter);
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

}

bool random_bytes(uint8_t* out, size_t size) {
#ifdef _WIN32
    return BCryptGenRandom(nullptr, out, static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
    std::FILE* file = std::fopen("/dev/urandom", "rb");
    if (!file) {
        return false;
    }
    size_t got = std::fread(out, 1, size, file);
    std::fclose(file);
    return got == size;
#endif
}

void exchange_key_pair(uint8_t secret[kKeySize], uint8_t public_key[kKeySize]) {
    if (!random_bytes(secret, kKeySize)) {
        std::fputs("crypto: the system random generator failed\n", stderr);
        std::abort();
    }
    crypto_x25519_public_key(public_key, secret);
}

bool exchange(const uint8_t secret[kKeySize], const uint8_t their_public[kKeySize], uint8_t shared[kKeySize]) {
    crypto_x25519(shared, secret, their_public);
    uint8_t zero[kKeySize] = {};
    uint8_t difference = 0;
    for (size_t i = 0; i < kKeySize; i++) {
        difference |= static_cast<uint8_t>(shared[i] ^ zero[i]);
    }
    return difference != 0;
}

void keyed_hash(const uint8_t key[kKeySize], const uint8_t* data, size_t size, uint8_t* out, size_t out_size) {
    crypto_blake2b_keyed(out, out_size, key, kKeySize, data, size);
}

bool equal16(const uint8_t* a, const uint8_t* b) {
    return crypto_verify16(a, b) == 0;
}

void wipe(void* data, size_t size) {
    crypto_wipe(data, size);
}

bool parse_secret(const char* hex, uint8_t out[kKeySize]) {
    if (!hex || std::strlen(hex) != kKeySize * 2) {
        return false;
    }
    for (size_t i = 0; i < kKeySize; i++) {
        int high = hex_value(hex[2 * i]);
        int low = hex_value(hex[2 * i + 1]);
        if (high < 0 || low < 0) {
            return false;
        }
        out[i] = static_cast<uint8_t>(high * 16 + low);
    }
    return true;
}

bool ReplayWindow::accepts(uint64_t counter) const {
    if (counter == 0) {
        return false;
    }
    if (counter > highest) {
        return true;
    }
    uint64_t age = highest - counter;
    if (age >= kWindowBits) {
        return false;
    }
    return (bitmap & (uint64_t{1} << age)) == 0;
}

void ReplayWindow::mark(uint64_t counter) {
    if (counter > highest) {
        uint64_t shift = counter - highest;
        bitmap = shift >= kWindowBits ? 0 : bitmap << shift;
        bitmap |= 1;
        highest = counter;
        return;
    }
    bitmap |= uint64_t{1} << (highest - counter);
}

size_t seal(Channel& channel, const uint8_t* aad, size_t aad_size, const uint8_t* plain, size_t plain_size, uint8_t* out) {
    uint64_t counter = ++channel.send_counter;
    uint8_t nonce[24];
    make_nonce(nonce, channel.send_id, counter);
    put64(out, counter);
    uint8_t* cipher = out + kCounterSize;
    uint8_t* tag = cipher + plain_size;
    crypto_aead_lock(cipher, tag, channel.key, nonce, aad, aad_size, plain, plain_size);
    return kCounterSize + plain_size + kTagSize;
}

bool open(Channel& channel, uint8_t sender_id, const uint8_t* aad, size_t aad_size, const uint8_t* packet, size_t packet_size, uint8_t* plain, size_t& plain_size) {
    if (packet_size < kOverhead) {
        return false;
    }
    uint64_t counter = get64(packet);
    if (!channel.receive.accepts(counter)) {
        return false;
    }
    size_t text_size = packet_size - kOverhead;
    const uint8_t* cipher = packet + kCounterSize;
    const uint8_t* tag = cipher + text_size;
    uint8_t nonce[24];
    make_nonce(nonce, sender_id, counter);
    if (crypto_aead_unlock(plain, tag, channel.key, nonce, aad, aad_size, cipher, text_size) != 0) {
        return false;
    }
    channel.receive.mark(counter);
    plain_size = text_size;
    return true;
}

}
