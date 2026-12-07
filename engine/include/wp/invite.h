#pragma once

#include <cstdint>
#include <string>

namespace wp::invite {

struct Invite {
    uint8_t address[4] = {};
    uint16_t port = 0;
    uint8_t language = 0;
    uint8_t pal60 = 1;
    uint8_t secret[32] = {};
};

std::string encode(const Invite& invite);
bool decode(const std::string& text, Invite& invite);
int apply_environment(std::string& message);

}
