// SPDX-License-Identifier: Apache-2.0
//
// Runs the test graphs of KhronosGroup/glTF-Test-Assets-Interactivity through the public API and
// scores them the way the assets ask to be scored: a graph announces itself with the custom event
// `test/onStart` (carrying how long it needs), ends with `test/onSuccess` or `test/onFailed`, and
// records each sub-test in a bool variable that the asset's test-Json file names.
//
//     nrgltf_run_assets <path to the checkout> [--known-failures <file>] [--verbose]
//
// With --known-failures, the run fails when an asset outside the list fails, or when a listed
// asset passes (so the list cannot go stale).
#include <nrgltf/nrgltf.h>

#include <simdjson.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct Run {
    bool started = false, succeeded = false, failed = false;
    double duration = 0;
    std::vector<std::string> log;
};

void on_event(void* user, const char* event_id, const char* const* value_ids, const nrgltf_value* values, size_t count) {
    Run& run = *static_cast<Run*>(user);
    const std::string_view id = event_id;
    if (id == "test/onStart") {
        run.started = true;
        for (size_t i = 0; i < count; ++i) {
            if (std::string_view(value_ids[i]) == "expectedDuration" && std::isfinite(values[i].numbers[0])) {
                run.duration = std::max(run.duration, values[i].numbers[0]);
            }
        }
    } else if (id == "test/onSuccess") {
        run.succeeded = true;
    } else if (id == "test/onFailed") {
        run.failed = true;
    }
}

void on_log(void* user, int, const char* message) { static_cast<Run*>(user)->log.emplace_back(message); }

struct SubTest {
    std::string name;
    size_t variable;
};

struct Case {
    std::string name;
    fs::path glb, oracle;
};

bool read_index(const fs::path& directory, const char* file, std::vector<Case>& cases) {
    simdjson::dom::parser parser;
    simdjson::dom::array entries;
    if (parser.load((directory / file).string()).get(entries) != simdjson::SUCCESS) { return false; }
    for (const simdjson::dom::element entry : entries) {
        std::string_view name, glb, oracle;
        if (entry["name"].get(name) != simdjson::SUCCESS || entry["variants"]["glTF-Binary"].get(glb) != simdjson::SUCCESS
            || entry["variants"]["test-Json"].get(oracle) != simdjson::SUCCESS) {
            return false;
        }
        const fs::path base = directory / fs::path(name);
        cases.push_back({std::string(name), base / "glTF-Binary" / fs::path(glb), base / "test-Json" / fs::path(oracle)});
    }
    return true;
}

bool read_sub_tests(const fs::path& oracle, std::vector<SubTest>& sub_tests) {
    simdjson::dom::parser parser;
    simdjson::dom::array tests;
    if (parser.load(oracle.string()).at_key("tests").get(tests) != simdjson::SUCCESS) { return false; }
    for (const simdjson::dom::element test : tests) {
        simdjson::dom::array entries;
        if (test["subTests"].get(entries) != simdjson::SUCCESS) { continue; }
        for (const simdjson::dom::element entry : entries) {
            std::string_view name;
            std::uint64_t variable = 0;
            if (entry["name"].get(name) != simdjson::SUCCESS || entry["successResultVarId"].get(variable) != simdjson::SUCCESS) { return false; }
            sub_tests.push_back({std::string(name), static_cast<size_t>(variable)});
        }
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <glTF-Test-Assets-Interactivity checkout> [--known-failures <file>] [--verbose]\n", argv[0]);
        return 2;
    }
    const fs::path directory = fs::path(argv[1]) / "Tests" / "Interactivity";
    bool verbose = false, have_known = false;
    std::set<std::string> known_failures;
    for (int i = 2; i < argc; ++i) {
        const std::string_view argument = argv[i];
        if (argument == "--verbose") {
            verbose = true;
        } else if (argument == "--known-failures" && i + 1 < argc) {
            have_known = true;
            std::ifstream file(argv[++i]);
            if (!file) { std::fprintf(stderr, "cannot read %s\n", argv[i]); return 2; }
            for (std::string line; std::getline(file, line);) {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) { line.pop_back(); }
                if (!line.empty() && line[0] != '#') { known_failures.insert(line); }
            }
        }
    }

    std::vector<Case> cases;
    if (!read_index(directory, "test-index.json", cases) || !read_index(directory, "mathtests-index.json", cases)) {
        std::fprintf(stderr, "cannot read the test indexes under %s\n", directory.string().c_str());
        return 2;
    }

    constexpr double kStep = 1.0 / 60.0;
    int passed = 0, sub_passed = 0, sub_total = 0, regressions = 0, stale = 0;
    for (const Case& test : cases) {
        std::vector<SubTest> sub_tests;
        std::string problem;
        int sub_failed = 0;
        std::vector<std::string> failed_names;
        Run run;
        nrgltf_asset* asset = nullptr;
        nrgltf_runtime* runtime = nullptr;
        if (!read_sub_tests(test.oracle, sub_tests)) {
            problem = "its test-Json file could not be read";
        } else if (nrgltf_asset_load_file(test.glb.string().c_str(), &asset) != NRGLTF_SUCCESS) {
            problem = "the asset could not be loaded";
        } else if (nrgltf_runtime_create(asset, &runtime) != NRGLTF_SUCCESS) {
            problem = std::string("the graph was rejected: ") + nrgltf_asset_interactivity_error(asset);
        } else {
            nrgltf_runtime_set_event_callback(runtime, on_event, &run);
            nrgltf_runtime_set_log_callback(runtime, on_log, &run);
            // stand in for a viewer: the asset's own camera, else one on +Z looking at the origin
            nrgltf_camera camera = {{0, 0, 5}, {0, 0, 0, 1}, false, 16.0 / 9.0, 0.7853981633974483, 0, 0, 0.1, 1000};
            nrgltf_runtime_get_scene_camera(runtime, 16.0 / 9.0, &camera);
            nrgltf_runtime_set_active_camera(runtime, &camera);
            nrgltf_result result = nrgltf_runtime_tick(runtime, 0);
            // run for as long as the graph asked for, plus a second, unless it reports earlier
            while (result == NRGLTF_SUCCESS && !run.succeeded && !run.failed
                   && nrgltf_runtime_time(runtime) < std::min(run.duration, 600.0) + 1.0) {
                result = nrgltf_runtime_tick(runtime, kStep);
            }
            if (result != NRGLTF_SUCCESS) { problem = std::string("tick failed: ") + nrgltf_result_string(result); }
            else if (!run.started) { problem = "the graph never sent test/onStart"; }
            else if (run.failed) { problem = "the graph sent test/onFailed"; }
            else if (!run.succeeded) { problem = "the graph sent neither test/onSuccess nor test/onFailed"; }
            for (const SubTest& sub_test : sub_tests) {
                nrgltf_value value;
                const bool ok = nrgltf_runtime_get_variable(runtime, sub_test.variable, &value) == NRGLTF_SUCCESS
                    && value.type == NRGLTF_TYPE_BOOL && value.numbers[0] != 0;
                if (!ok) { ++sub_failed; failed_names.push_back(sub_test.name); }
            }
            if (problem.empty() && sub_failed > 0) { problem = "sub-tests failed"; }
        }
        nrgltf_runtime_destroy(runtime);
        nrgltf_asset_destroy(asset);

        const int count = static_cast<int>(sub_tests.size());
        sub_total += count;
        sub_passed += runtime != nullptr ? count - sub_failed : 0;
        const bool known = known_failures.contains(test.name);
        if (problem.empty()) {
            ++passed;
            if (known) { ++stale; std::printf("PASSES BUT LISTED AS A KNOWN FAILURE %s\n", test.name.c_str()); }
        } else {
            if (have_known && !known) { ++regressions; }
            std::printf("%s %s: %s (%d/%d sub-tests)\n", known ? "known failure" : "FAILED", test.name.c_str(), problem.c_str(),
                        runtime != nullptr ? count - sub_failed : 0, count);
            if (verbose) {
                for (const std::string& name : failed_names) { std::printf("    sub-test: %s\n", name.c_str()); }
                for (const std::string& line : run.log) { std::printf("    log: %s\n", line.c_str()); }
            }
        }
    }

    std::printf("test assets passed: %d/%zu\n", passed, cases.size());
    std::printf("sub-tests passed: %d/%d\n", sub_passed, sub_total);
    if (have_known) { return regressions == 0 && stale == 0 ? 0 : 1; }
    return passed == static_cast<int>(cases.size()) ? 0 : 1;
}
