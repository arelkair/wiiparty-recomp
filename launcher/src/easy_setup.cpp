#include "easy_setup.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "disc_id.h"
#include "payload.h"
#include "project.h"
#include "runner.h"
#include "sha256.h"
#include "subprocess.h"
#include "toolchain.h"
#include "updater.h"
#include "wp/settings.h"

namespace {

namespace fs = std::filesystem;

constexpr const char* kPrepared = "prepared";
constexpr const char* kExtracted = "games/wiiparty/extracted";
constexpr const char* kIncoming = "games/wiiparty/extracted.incoming";

void say(const std::string& line) {
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

std::string progress_line(float value, const std::string& text) {
    char number[32];
    std::snprintf(number, sizeof(number), "%.3f", std::min(std::max(value, 0.0f), 1.0f));
    return std::string("progress ") + number + " " + text;
}

std::string read_disc_id(const fs::path& extracted) {
    std::ifstream file(extracted / "sys" / "boot.bin", std::ios::binary);
    char id[6] = {};
    file.read(id, sizeof(id));
    std::string text(id, sizeof(id));
    return file && valid_disc_id(text) ? text : std::string();
}

std::set<std::string> supported_dol_hashes(const fs::path& root) {
    std::set<std::string> hashes;
    std::ifstream file(root / "games" / kGame / "game.toml", std::ios::binary);
    const std::string prefix = "[versions.";
    for (std::string line; std::getline(file, line);) {
        if (line.compare(0, prefix.size(), prefix) == 0 && line.size() >= prefix.size() + 64) {
            hashes.insert(line.substr(prefix.size(), 64));
        }
    }
    return hashes;
}

int compile_jobs() {
    int cores = SDL_GetNumLogicalCPUCores();
    if (cores <= 0) {
        cores = static_cast<int>(std::thread::hardware_concurrency());
    }
    if (cores <= 0) {
        cores = 1;
    }
    int memory = SDL_GetSystemRAM();
    int by_memory = memory > 0 ? (memory - 1536) / 640 : cores;
    return std::clamp(by_memory, 1, cores);
}

bool read_stamp(const fs::path& path, std::string& revision, std::string& dol, std::string& game, std::string& size, std::string& stamp_time) {
    std::ifstream file(path, std::ios::binary);
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.rfind("revision=", 0) == 0) {
            revision = line.substr(9);
        } else if (line.rfind("dol=", 0) == 0) {
            dol = line.substr(4);
        } else if (line.rfind("game=", 0) == 0) {
            game = line.substr(5);
        } else if (line.rfind("size=", 0) == 0) {
            size = line.substr(5);
        } else if (line.rfind("time=", 0) == 0) {
            stamp_time = line.substr(5);
        }
    }
    return !revision.empty() && !dol.empty();
}

std::string normalized_path(const std::string& path) {
    std::error_code error;
    fs::path absolute = fs::absolute(path_from(path), error);
    return error ? path_from(path).lexically_normal().string() : absolute.lexically_normal().string();
}

bool stamp_matches(const Project& project, const std::string& game) {
    std::string revision;
    std::string dol;
    std::string stamp_game;
    std::string stamp_size;
    std::string stamp_time;
    std::error_code error;
    if (!read_stamp(project.root / "bin" / kPrepared, revision, dol, stamp_game, stamp_size, stamp_time)) {
        return false;
    }
    if (revision != payload_revision() || !project.extracted()) {
        return false;
    }
    if (!game.empty()) {
        if (stamp_game != normalized_path(game)) {
            return false;
        }
        fs::path copy = path_from(normalized_path(game));
        if (!fs::exists(copy, error)) {
            return false;
        }
        if (std::to_string(fs::file_size(copy, error)) != stamp_size || error) {
            return false;
        }
        auto modified = fs::last_write_time(copy, error);
        if (error || std::to_string(static_cast<long long>(modified.time_since_epoch().count())) != stamp_time) {
            return false;
        }
    }
    fs::path executable = project.packaged ? project.installed_executable() : project.built_executable();
    if (!fs::exists(executable, error)) {
        return false;
    }
    fs::path main_dol = project.extracted_folder() / "sys" / "main.dol";
    if (!fs::exists(main_dol, error) || sha256_of(main_dol) != dol) {
        return false;
    }
    return project.translation_current();
}

bool write_stamp(const Project& project, const std::string& game) {
    std::error_code error;
    fs::path folder = project.root / "bin";
    fs::create_directories(folder, error);
    fs::path main_dol = project.extracted_folder() / "sys" / "main.dol";
    std::ofstream file(folder / kPrepared, std::ios::binary | std::ios::trunc);
    file << "revision=" << payload_revision() << "\n";
    file << "dol=" << sha256_of(main_dol) << "\n";
    if (!game.empty()) {
        fs::path copy = path_from(normalized_path(game));
        file << "game=" << normalized_path(game) << "\n";
        file << "size=" << fs::file_size(copy, error) << "\n";
        auto modified = fs::last_write_time(copy, error);
        file << "time=" << static_cast<long long>(modified.time_since_epoch().count()) << "\n";
    }
    return static_cast<bool>(file);
}

void add_program(std::vector<Step>& steps, const char* title, const std::string& program, std::vector<std::string> arguments, float weight) {
    Step step;
    step.title = title;
    step.program = program;
    step.arguments = std::move(arguments);
    step.weight = weight;
    steps.push_back(std::move(step));
}

std::string resolved_root(const std::string& data_path) {
    std::string value = data_path;
    if (value.empty()) {
        value = environment_value("RECOMPLAUNCHER_DATA");
    }
    if (value.empty()) {
        return {};
    }
    std::error_code error;
    fs::path root = fs::absolute(path_from(value), error);
    return error ? path_from(value).lexically_normal().string() : root.lexically_normal().string();
}

int run_prepare(const fs::path& root, const std::string& game) {
    Project project;
    project.root = root;
    project.packaged = payload_available();
    if (!project.packaged) {
        say("This build cannot unpack the game sources.");
        return 1;
    }
    std::error_code error;
    fs::create_directories(root, error);
    if (error) {
        say("The data folder could not be created: " + error.message());
        return 1;
    }
    fs::current_path(root, error);
    if (error) {
        say("The data folder could not be opened: " + error.message());
        return 1;
    }
    if (stamp_matches(project, game)) {
        say(progress_line(1.0f, "Already built"));
        return 0;
    }
    fs::remove(root / "bin" / kPrepared, error);
    fs::remove_all(root / kIncoming, error);

    fs::create_directories(root / "games" / kGame, error);
    wp::settings::load(utf8_of(root / project.settings_file()));

    Toolchain toolchain(root / "build" / "deps" / "toolchain", launcher_path().parent_path() / "tools");
    toolchain.add_to_path();
    std::vector<ToolStatus> tools = toolchain.inspect();

    std::vector<Step> steps;
    {
        Step prepare;
        prepare.title = "Preparing the game sources";
        prepare.weight = 1.0f;
        prepare.action = [root](std::string& message) { return extract_payload(root, message); };
        steps.push_back(std::move(prepare));
    }
    for (Step& step : toolchain.preparation(tools, false)) {
        steps.push_back(std::move(step));
    }

    std::mutex reason_mutex;
    std::string wrong_reason;
    auto set_wrong = [&](const std::string& reason) {
        std::lock_guard<std::mutex> lock(reason_mutex);
        wrong_reason = reason;
    };
    const bool have_copy = !game.empty();
    if (!have_copy && !project.extracted()) {
        say("No copy of Wii Party was found. Pick your disc image in RecompLauncher.");
        return 1;
    }
    if (have_copy) {
        Step verify;
        verify.title = "Checking the disc image";
        verify.weight = 1.0f;
        verify.action = [game, &set_wrong](std::string& message) {
            std::string nodtool = find_program("nodtool");
            if (nodtool.empty()) {
                message = "nodtool was not found.";
                return false;
            }
            std::string output = capture(nodtool, {"--no-color", "verify", game});
            if (output.empty()) {
                set_wrong("The disc image could not be read. Check that it is a Wii Party disc image.");
                message = "The disc image could not be read. Check that it is a Wii Party disc image.";
                return false;
            }
            if (output.find("\xE2\x9D\x8C") != std::string::npos) {
                set_wrong("The disc image is damaged or could not be read.");
                message = "The disc image is damaged or could not be read.";
                return false;
            }
            return true;
        };
        steps.push_back(std::move(verify));

        Step extract;
        extract.title = "Extracting the disc image";
        extract.program = "nodtool";
        extract.arguments = {"extract", game, kIncoming};
        extract.weight = 2.0f;
        steps.push_back(std::move(extract));

        Step check;
        check.title = "Checking the extracted game";
        check.weight = 1.0f;
        check.action = [root, &set_wrong](std::string& message) {
            fs::path incoming = root / kIncoming;
            auto fail = [&](const std::string& reason) {
                std::error_code ignored;
                fs::remove_all(incoming, ignored);
                set_wrong(reason);
                message = reason;
                return false;
            };
            std::string id = read_disc_id(incoming);
            if (id.empty()) {
                return fail("The disc image has no valid Wii disc ID.");
            }
            std::error_code error;
            fs::path dol = incoming / "sys" / "main.dol";
            if (!fs::exists(dol, error)) {
                return fail("The disc image does not contain the game executable.");
            }
            std::set<std::string> supported = supported_dol_hashes(root);
            if (!supported.empty() && !supported.count(sha256_of(dol))) {
                return fail("This disc version (" + id + ") is not supported.");
            }
            fs::path extracted = root / kExtracted;
            fs::remove_all(extracted, error);
            fs::rename(incoming, extracted, error);
            if (error) {
                return fail("The extracted game could not be prepared: " + error.message());
            }
            return true;
        };
        steps.push_back(std::move(check));
    }

    std::vector<std::string> sdl_arguments = {"tools/fetch_sdl.py"};
    fs::path sdl_archive = launcher_path().parent_path() / "tools" / "sdl3" / "SDL3-devel-3.4.16-mingw.tar.gz";
    if (fs::exists(sdl_archive, error)) {
        sdl_arguments.push_back("--archive");
        sdl_arguments.push_back(utf8_of(sdl_archive));
    }
    add_program(steps, "Checking SDL3", toolchain.python(), sdl_arguments, 1.0f);
    add_program(steps, "Unpacking the game modules", toolchain.python(), {"recompiler/unpack_rels.py"}, 1.0f);
    add_program(steps, "Translating the main executable", toolchain.python(), {"recompiler/recomp.py"}, 1.0f);
    add_program(steps, "Translating the game modules", toolchain.python(), {"recompiler/recomp_rel.py", "--all"}, 3.0f);
    add_program(steps, "Linking the main executable", toolchain.python(), {"recompiler/recomp.py"}, 1.0f);
    add_program(steps, "Linking the game modules", toolchain.python(), {"recompiler/recomp_rel.py", "--all"}, 3.0f);
    add_program(steps, "Translating the audio microcode", toolchain.python(), {"recompiler/dsp/recomp_dsp.py"}, 1.0f);
    auto translated = std::make_shared<int>(-1);
    for (size_t i = steps.size() - 6; i < steps.size(); i++) {
        steps[i].skip = [project, translated] {
            if (*translated < 0) {
                *translated = project.translation_current() ? 1 : 0;
            }
            return *translated == 1;
        };
    }

    SDL_Init(0);
    int jobs = compile_jobs();
    std::vector<std::string> configure = {"-S", ".", "-B", "build/out", "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", std::string("-DWP_GAME=") + kGame};
#ifndef _WIN32
    configure.push_back("-DWP_REQUIRE_SDL3=ON");
    configure.push_back("-DWP_FETCH_SDL3=ON");
#endif
    add_program(steps, "Configuring the build", "cmake", configure, 1.0f);
    add_program(steps, "Building the game", "cmake", {"--build", "build/out", "--parallel", std::to_string(jobs), "--target", kGame}, 24.0f);

    Runner runner;
    runner.start(std::move(steps), root, [] {});
    std::vector<std::string> log;
    auto drain = [&]() {
        std::vector<std::string> lines;
        runner.take_output(lines);
        for (std::string& line : lines) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            log.push_back(std::move(line));
            if (log.size() > 600) {
                log.erase(log.begin(), log.begin() + 200);
            }
        }
    };
    float last_progress = -1.0f;
    std::string last_title;
    auto last_print = std::chrono::steady_clock::now();
    while (runner.running()) {
        RunnerView view = runner.view();
        std::string title = view.current >= 0 && view.current < static_cast<int>(view.titles.size()) ? view.titles[static_cast<size_t>(view.current)] : std::string();
        float progress = std::min(view.progress, 0.99f);
        auto now = std::chrono::steady_clock::now();
        if (title != last_title || progress >= last_progress + 0.01f || now - last_print >= std::chrono::seconds(5)) {
            say(progress_line(progress, title.empty() ? "Preparing the build" : title));
            last_progress = progress;
            last_title = title;
            last_print = now;
        }
        drain();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    drain();
    RunnerView view = runner.view();
    if (view.outcome == Outcome::Success) {
        for (const char* test : {"lifted_tests", "runtime_tests", "translator_tests"}) {
            fs::path built = project.root / "build" / "out" / test;
            fs::remove(built, error);
            fs::remove(built.concat(".exe"), error);
        }
        project.store_translation_stamp();
        std::string message;
        if (project.packaged && !project.install_game(message)) {
            say("The built game could not be installed: " + message);
            return 1;
        }
        if (!write_stamp(project, game)) {
            say("The build marker could not be written.");
            return 1;
        }
        say(progress_line(1.0f, "Ready"));
        return 0;
    }

    fs::create_directories(project.root / "build", error);
    std::ofstream install_log(project.root / "build" / "install.log", std::ios::binary | std::ios::trunc);
    for (const std::string& line : log) {
        install_log << line << '\n';
    }
    install_log.close();
    fs::remove_all(project.root / kIncoming, error);
    size_t from = log.size() > 12 ? log.size() - 12 : 0;
    for (size_t i = from; i < log.size(); i++) {
        if (!log[i].empty()) {
            say(log[i]);
        }
    }
    std::lock_guard<std::mutex> lock(reason_mutex);
    if (!wrong_reason.empty()) {
        say("wrong-input game " + wrong_reason);
    } else {
        say("The build did not finish. Check the lines above, or the install log at " + utf8_of(project.root / "build" / "install.log") + ".");
    }
    return 1;
}

int run_play(const fs::path& root) {
    Project project;
    project.root = root;
    project.packaged = payload_available();
    std::error_code error;
    fs::path executable = project.packaged && fs::exists(project.installed_executable(), error) ? project.installed_executable() : project.built_executable();
    if (!fs::exists(executable, error)) {
        say("The game is not built yet. Run Easy Setup first.");
        return 1;
    }
    fs::create_directories(root / "logs", error);
    fs::create_directories(root / "games" / kGame, error);
    wp::settings::load(utf8_of(root / project.settings_file()));
    set_environment("WP_LOG_FILE", utf8_of(fs::absolute(root / "logs" / "game.log", error)).c_str());
    Process process;
    std::string failure;
    if (!process.start(utf8_of(fs::absolute(executable)), {}, root, false, failure)) {
        say("The game could not start: " + failure);
        return 1;
    }
    char buffer[4096];
    while (process.read(buffer, sizeof(buffer))) {
    }
    return process.wait();
}

}

int run_easy_setup(bool prepare, bool play, const std::string& data_path, const std::string& game_path) {
    std::string root_text = resolved_root(data_path);
    if (root_text.empty()) {
        say("The data folder was not given. Pass --data=<folder> or set RECOMPLAUNCHER_DATA.");
        return 2;
    }
    if (prepare && play) {
        say("Use either --prepare or --play, not both.");
        return 2;
    }
    fs::path root = path_from(root_text);
    return prepare ? run_prepare(root, game_path) : run_play(root);
}
