#include "wp/online_profile.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "wp/log.h"
#include "wp/netplay.h"
#include "wp/vclock.h"

namespace wp::online {

namespace {

namespace fs = std::filesystem;

constexpr const char* kLanguages[] = {"en", "de", "fr", "es", "it", "nl"};
constexpr const char* kMarker = ".wp-online-session";

Profile g_profile;

[[noreturn]] void fail(const char* format, ...) {
    char message[320];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(message, sizeof message, format, arguments);
    va_end(arguments);
    log::write("net", "%s", message);
    std::fprintf(stderr, "%s\n", message);
    std::fflush(stderr);
    std::_Exit(2);
}

uint64_t fnv_file(const fs::path& path, uint64_t hash) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        fail("online profile: cannot read %s", path.string().c_str());
    }
    char buffer[65536];
    while (file) {
        file.read(buffer, sizeof buffer);
        std::streamsize count = file.gcount();
        for (std::streamsize i = 0; i < count; i++) {
            hash ^= static_cast<uint8_t>(buffer[i]);
            hash *= 0x100000001B3ull;
        }
    }
    return hash;
}

void set_environment(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

}

bool configured() {
    return netplay::configured() || (std::getenv("WP_DETERMINISM_PROFILE") != nullptr && vclock::deterministic());
}

const Profile& profile() {
    return g_profile;
}

const char* language_name(uint8_t language) {
    return language < sizeof kLanguages / sizeof kLanguages[0] ? kLanguages[language] : "?";
}

std::string prepare(const std::string& game_directory, const std::string& extracted_directory) {
    const char* language_text = std::getenv("WP_NET_LANGUAGE");
    std::string language = language_text ? language_text : "en";
    int found = -1;
    for (size_t i = 0; i < sizeof kLanguages / sizeof kLanguages[0]; i++) {
        if (language == kLanguages[i]) {
            found = static_cast<int>(i);
        }
    }
    if (found < 0) {
        fail("online profile: WP_NET_LANGUAGE must be one of en, de, fr, es, it, nl");
    }
    const char* pal_text = std::getenv("WP_NET_PAL60");
    int pal60 = pal_text ? std::atoi(pal_text) : 1;
    g_profile.language = static_cast<uint8_t>(found);
    g_profile.pal60 = pal60 ? 1 : 0;
    g_profile.widescreen = 1;
    fs::path extracted(extracted_directory);
    uint64_t disc = 0xCBF29CE484222325ull;
    disc = fnv_file(extracted / "sys" / "boot.bin", disc);
    disc = fnv_file(extracted / "sys" / "main.dol", disc);
    g_profile.disc = disc;
    set_environment("WP_LANGUAGE", kLanguages[found]);
    set_environment("WP_PAL60", g_profile.pal60 ? "1" : "0");

    const char* slot_text = std::getenv("WP_NET_SLOT");
    unsigned slot = slot_text ? static_cast<unsigned>(std::atoi(slot_text)) : 0;
    std::error_code error;
    fs::path game = fs::weakly_canonical(fs::path(game_directory), error);
    fs::path online = game / "online";
    bool network = std::getenv("WP_NET_ADDRS") != nullptr;
    fs::path session = online / (network ? "slot" + std::to_string(slot) : std::string("check"));
    if (session.parent_path().filename() != "online" || session.parent_path().parent_path() != game) {
        fail("online profile: the session folder is not where it should be");
    }
    if (fs::exists(session, error)) {
        if (!fs::exists(session / kMarker, error)) {
            fail("online profile: %s exists and was not made by an online session, so it is not touched", session.string().c_str());
        }
        fs::remove_all(session, error);
        if (error) {
            fail("online profile: the previous session folder could not be cleared: %s", error.message().c_str());
        }
    }
    fs::create_directories(session / "nand", error);
    if (error) {
        fail("online profile: cannot create %s: %s", session.string().c_str(), error.message().c_str());
    }
    std::ofstream(session / kMarker).put('\n');
    log::write("net", "online profile: language %s, pal60 %d, widescreen %d, disc %016llx; the local settings, save, Miis and SRAM are not used", language.c_str(), g_profile.pal60,
               g_profile.widescreen, static_cast<unsigned long long>(g_profile.disc));
    log::write("net", "online session folder: %s", session.string().c_str());
    return (session / "nand").string();
}

}
