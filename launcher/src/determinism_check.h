#pragma once

#include <atomic>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

struct DeterminismResult {
    enum class Status { Match, Diverged, NoReference, Error };

    Status status = Status::Error;
    int compared = 0;
    int expected = 0;
    int diverged_index = 0;
    int diverged_retrace = 0;
    std::string expected_hash;
    std::string actual_hash;
    std::string detail;
    std::string disc_id;
    std::string disc_hash;
    std::string fingerprint;
    std::string reference_fingerprint;
    std::string log_tail;
    int exit_code = 0;
    double seconds = 0.0;
    std::vector<std::pair<int, std::string>> samples;
};

struct DeterminismReference {
    std::string disc;
    int every = 0;
    int frames = 0;
    std::string engine;
    std::vector<std::pair<int, std::string>> checkpoints;
};

bool parse_determinism_reference(const std::string& text, DeterminismReference& reference);
DeterminismResult judge_determinism(const DeterminismReference* reference, const std::string& log_text);
DeterminismResult run_determinism_check(const std::filesystem::path& root, const std::filesystem::path& executable, const std::string& disc_id, std::atomic<int>& percent,
                                        std::atomic<bool>& cancel);
std::string determinism_samples_text(const DeterminismResult& result);
