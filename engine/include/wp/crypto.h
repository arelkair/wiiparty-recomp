#pragma once

#include <cstddef>
#include <cstdint>

namespace wp::crypto {

constexpr size_t kKeySize = 32;
constexpr size_t kTagSize = 16;
constexpr size_t kCounterSize = 8;
constexpr size_t kOverhead = kCounterSize + kTagSize;

bool random_bytes(uint8_t* out, size_t size);
void exchange_key_pair(uint8_t secret[kKeySize], uint8_t public_key[kKeySize]);
bool exchange(const uint8_t secret[kKeySize], const uint8_t their_public[kKeySize], uint8_t shared[kKeySize]);
void keyed_hash(const uint8_t key[kKeySize], const uint8_t* data, size_t size, uint8_t* out, size_t out_size);
bool equal16(const uint8_t* a, const uint8_t* b);
void wipe(void* data, size_t size);
bool parse_secret(const char* hex, uint8_t out[kKeySize]);

struct ReplayWindow {
    uint64_t highest = 0;
    uint64_t bitmap = 0;

    bool accepts(uint64_t counter) const;
    void mark(uint64_t counter);
};

struct Channel {
    uint8_t key[kKeySize] = {};
    uint8_t send_id = 0;
    uint64_t send_counter = 0;
    ReplayWindow receive;
    bool ready = false;
};

size_t seal(Channel& channel, const uint8_t* aad, size_t aad_size, const uint8_t* plain, size_t plain_size, uint8_t* out);
bool open(Channel& channel, uint8_t sender_id, const uint8_t* aad, size_t aad_size, const uint8_t* packet, size_t packet_size, uint8_t* plain, size_t& plain_size);

}
