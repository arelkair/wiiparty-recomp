#pragma once

#include <cstdint>
#include <string>

namespace wp::online {

struct Profile {
    uint8_t language = 0;
    uint8_t pal60 = 1;
    uint8_t widescreen = 1;
    uint64_t disc = 0;
};

bool configured();
std::string prepare(const std::string& game_directory, const std::string& extracted_directory);
const Profile& profile();
const char* language_name(uint8_t language);

}
