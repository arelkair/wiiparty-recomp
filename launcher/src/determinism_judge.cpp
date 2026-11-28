#include "determinism_check.h"

#include <algorithm>
#include <cstdlib>
#include <sstream>

namespace {

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream stream(text);
    for (std::string line; std::getline(stream, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(line);
    }
    return lines;
}

bool starts_with(const std::string& text, const char* prefix) {
    return text.compare(0, std::char_traits<char>::length(prefix), prefix) == 0;
}

bool is_hex16(const std::string& text) {
    if (text.size() != 16) {
        return false;
    }
    return std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::string after_category(const std::string& line, const char* category) {
    size_t at = line.find(category);
    if (at == std::string::npos) {
        return {};
    }
    return line.substr(at + std::char_traits<char>::length(category));
}

std::string trim(const std::string& text) {
    size_t first = text.find_first_not_of(" \t");
    if (first == std::string::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

struct ParsedLog {
    std::vector<std::pair<int, std::string>> samples;
    std::string disc_hash;
    std::string fingerprint;
    std::string crash;
    int ended_after = -1;
    std::string tail;
};

ParsedLog parse_log(const std::string& log_text) {
    ParsedLog parsed;
    std::vector<std::string> lines = split_lines(log_text);
    for (const std::string& line : lines) {
        size_t retrace = line.find("determinism");
        if (retrace != std::string::npos) {
            size_t at = line.find("retrace ", retrace);
            size_t total = line.find(" total ", retrace);
            if (at != std::string::npos && total != std::string::npos) {
                int index = std::atoi(line.c_str() + at + 8);
                std::string hash = trim(line.substr(total + 7, 16));
                if (is_hex16(hash)) {
                    parsed.samples.emplace_back(index, hash);
                }
            }
        }
        size_t profile = line.find("online profile: ");
        if (profile != std::string::npos) {
            size_t disc = line.find(" disc ", profile);
            if (disc != std::string::npos) {
                std::string hash = line.substr(disc + 6, 16);
                if (is_hex16(hash)) {
                    parsed.disc_hash = hash;
                }
            }
        }
        if (parsed.fingerprint.empty()) {
            std::string build = after_category(line, " boot    build ");
            if (!build.empty()) {
                parsed.fingerprint = trim(build);
            }
        }
        size_t crash = line.find(" crash ");
        if (crash != std::string::npos && parsed.crash.empty()) {
            parsed.crash = trim(line.substr(crash + 7));
        }
        size_t ended = line.find("replay: the record ends after frame ");
        if (ended != std::string::npos) {
            parsed.ended_after = std::atoi(line.c_str() + ended + std::char_traits<char>::length("replay: the record ends after frame "));
        }
    }
    size_t from = lines.size() > 6 ? lines.size() - 6 : 0;
    for (size_t i = from; i < lines.size(); i++) {
        parsed.tail += lines[i] + "\n";
    }
    return parsed;
}

}

bool parse_determinism_reference(const std::string& text, DeterminismReference& reference) {
    reference = DeterminismReference{};
    std::vector<std::string> lines = split_lines(text);
    if (lines.empty() || lines[0] != "wpdet 1") {
        return false;
    }
    for (size_t i = 1; i < lines.size(); i++) {
        const std::string& line = lines[i];
        if (line.empty()) {
            continue;
        }
        if (starts_with(line, "disc ")) {
            reference.disc = trim(line.substr(5));
        } else if (starts_with(line, "every ")) {
            reference.every = std::atoi(line.c_str() + 6);
        } else if (starts_with(line, "frames ")) {
            reference.frames = std::atoi(line.c_str() + 7);
        } else if (starts_with(line, "engine ")) {
            reference.engine = trim(line.substr(7));
        } else {
            size_t space = line.find(' ');
            if (space == std::string::npos) {
                return false;
            }
            int index = std::atoi(line.c_str());
            std::string hash = trim(line.substr(space + 1));
            if (index <= 0 || !is_hex16(hash)) {
                return false;
            }
            reference.checkpoints.emplace_back(index, hash);
        }
    }
    return is_hex16(reference.disc) && reference.frames > 0 && !reference.checkpoints.empty();
}

DeterminismResult judge_determinism(const DeterminismReference* reference, const std::string& log_text) {
    DeterminismResult result;
    ParsedLog parsed = parse_log(log_text);
    result.samples = parsed.samples;
    result.disc_hash = parsed.disc_hash;
    result.fingerprint = parsed.fingerprint;
    result.log_tail = parsed.tail;
    if (!parsed.crash.empty()) {
        result.status = DeterminismResult::Status::Error;
        result.detail = "the game crashed: " + parsed.crash;
        return result;
    }
    if (parsed.ended_after < 0 || parsed.samples.empty()) {
        result.status = DeterminismResult::Status::Error;
        result.detail = "the game stopped before the end of the recorded session";
        return result;
    }
    if (!reference) {
        result.status = DeterminismResult::Status::NoReference;
        result.compared = static_cast<int>(parsed.samples.size());
        return result;
    }
    result.expected = static_cast<int>(reference->checkpoints.size());
    result.reference_fingerprint = reference->engine;
    if (reference->disc != parsed.disc_hash) {
        result.status = DeterminismResult::Status::NoReference;
        result.compared = static_cast<int>(parsed.samples.size());
        result.detail = "the files of this disc differ from the ones the reference was made with";
        return result;
    }
    for (size_t i = 0; i < reference->checkpoints.size(); i++) {
        const auto& wanted = reference->checkpoints[i];
        auto found = std::find_if(parsed.samples.begin(), parsed.samples.end(), [&](const auto& sample) { return sample.first == wanted.first; });
        if (found == parsed.samples.end() || found->second != wanted.second) {
            result.status = DeterminismResult::Status::Diverged;
            result.diverged_index = static_cast<int>(i) + 1;
            result.diverged_retrace = wanted.first;
            result.expected_hash = wanted.second;
            result.actual_hash = found == parsed.samples.end() ? std::string("(missing)") : found->second;
            result.compared = static_cast<int>(i);
            return result;
        }
    }
    result.status = DeterminismResult::Status::Match;
    result.compared = result.expected;
    return result;
}

std::string determinism_samples_text(const DeterminismResult& result) {
    std::string text;
    for (const auto& [index, hash] : result.samples) {
        text += std::to_string(index) + " " + hash + "\n";
    }
    return text;
}
