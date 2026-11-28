#include "determinism_check.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <thread>

#include "subprocess.h"

namespace {

constexpr const char* kSession = "session1.wpin";
constexpr int kFrameBytes = 24;

std::string read_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

void set_variable(const char* name, const std::string& value) {
    set_environment(name, value.c_str());
}

int last_retrace_in(const std::filesystem::path& log) {
    std::ifstream file(log, std::ios::binary);
    if (!file) {
        return 0;
    }
    file.seekg(0, std::ios::end);
    std::streamoff size = file.tellg();
    std::streamoff back = std::min<std::streamoff>(size, 8192);
    file.seekg(size - back);
    std::string chunk(static_cast<size_t>(back), '\0');
    file.read(chunk.data(), back);
    int found = 0;
    size_t at = 0;
    while ((at = chunk.find("retrace ", at)) != std::string::npos) {
        found = std::atoi(chunk.c_str() + at + 8);
        at += 8;
    }
    return found;
}

}

DeterminismResult run_determinism_check(const std::filesystem::path& root, const std::filesystem::path& executable, const std::string& disc_id, std::atomic<int>& percent,
                                        std::atomic<bool>& cancel) {
    namespace fs = std::filesystem;
    DeterminismResult result;
    result.disc_id = disc_id;
    fs::path folder = root / "games" / "wiiparty" / "determinism";
    fs::path session = folder / kSession;
    std::error_code error;
    if (!fs::exists(session, error)) {
        result.detail = "the recorded session is missing from this install; update the game";
        return result;
    }
    if (!fs::exists(executable, error)) {
        result.detail = "the game is not installed";
        return result;
    }
    DeterminismReference reference;
    bool has_reference = false;
    if (!disc_id.empty()) {
        std::string text = read_text(folder / ("ref-" + disc_id + ".txt"));
        has_reference = parse_determinism_reference(text, reference);
    }
    int frames = has_reference ? reference.frames : static_cast<int>(std::max<uintmax_t>(1, (fs::file_size(session, error) - 8) / kFrameBytes));
    fs::path log = root / "logs" / "determinism.log";
    fs::create_directories(log.parent_path(), error);
    auto modified = fs::last_write_time(log, error);
    if (!error && fs::file_time_type::clock::now() - modified < std::chrono::seconds(15)) {
        result.detail = "another check is already running";
        return result;
    }
    fs::remove(log, error);

    const char* cleared[] = {"WP_NET_ADDRS", "WP_NET_SLOT", "WP_NET_SECRET", "WP_NET_LANGUAGE", "WP_NET_PAL60", "WP_NET_LOSS", "WP_NET_LATENCY_MS", "WP_NET_JITTER_MS", "WP_INPUT_SCRIPT",
                             "WP_INPUT_RECORD", "WP_INPUT_DELAY", "WP_INPUT_BUTTONS", "WP_LANGUAGE", "WP_PAL60", "WP_SCRIPT_CLOCK", "WP_NO_RENDER", "WP_SAVE_FRAME", "WP_CAPTURE_AT",
                             "WP_GPU_THREAD", "WP_DETERMINISM_CHUNK", "WP_DETERMINISM_DUMP", "WP_INPUT_HASH", "WP_COPY_WAIT"};
    const char* assigned[] = {"WP_DETERMINISTIC", "WP_DETERMINISTIC_TURBO", "WP_DETERMINISM_EVERY", "WP_DETERMINISM_PROFILE", "WP_HEADLESS", "WP_SCALE", "WP_INPUT_REPLAY", "WP_LOG_FILE"};
    std::vector<std::pair<std::string, std::string>> saved;
    for (const char* name : cleared) {
        saved.emplace_back(name, environment_value(name));
        set_environment(name, nullptr);
    }
    for (const char* name : assigned) {
        saved.emplace_back(name, environment_value(name));
    }
    set_variable("WP_DETERMINISTIC", "1");
    set_variable("WP_DETERMINISTIC_TURBO", "1");
    set_variable("WP_DETERMINISM_EVERY", "120");
    set_variable("WP_DETERMINISM_PROFILE", "1");
    set_variable("WP_HEADLESS", "1");
    set_variable("WP_SCALE", "1");
    set_variable("WP_INPUT_REPLAY", utf8_of(session));
    set_variable("WP_LOG_FILE", utf8_of(log));

    auto started = std::chrono::steady_clock::now();
    Process process;
    std::string failure;
    bool launched = process.start(utf8_of(executable), {}, root, true, failure);
    for (const auto& [name, value] : saved) {
        set_environment(name.c_str(), value.empty() ? nullptr : value.c_str());
    }
    if (!launched) {
        result.detail = "the game could not be started: " + failure;
        return result;
    }
    std::atomic<bool> finished{false};
    std::thread drain([&] {
        char buffer[4096];
        while (process.read(buffer, sizeof buffer) > 0) {
        }
        finished = true;
    });
    constexpr auto kLimit = std::chrono::minutes(40);
    bool timed_out = false;
    while (!finished) {
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        percent = std::min(99, last_retrace_in(log) * 100 / std::max(frames, 1));
        if (cancel) {
            process.kill();
        } else if (std::chrono::steady_clock::now() - started > kLimit) {
            timed_out = true;
            process.kill();
        }
    }
    drain.join();
    result.exit_code = process.wait();
    result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    percent = 100;
    std::string log_text = read_text(log);
    DeterminismResult judged = judge_determinism(has_reference ? &reference : nullptr, log_text);
    judged.disc_id = disc_id;
    judged.exit_code = result.exit_code;
    judged.seconds = result.seconds;
    if (cancel) {
        judged.status = DeterminismResult::Status::Error;
        judged.detail = "the check was cancelled";
    } else if (timed_out) {
        judged.status = DeterminismResult::Status::Error;
        judged.detail = "the check did not finish in 40 minutes";
    } else if (judged.status == DeterminismResult::Status::Error && judged.detail.empty()) {
        judged.detail = "the check could not be read";
    }
    return judged;
}

