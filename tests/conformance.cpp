// SPDX-License-Identifier: Apache-2.0
//
// Loads every asset of KhronosGroup/glTF-Test-Assets-Interactivity through the public API. Assets
// under an `invalid` folder each break one validation rule and must be rejected; every other
// asset that carries KHR_interactivity must be accepted.
//
//     nrgltf_conformance <path to the checkout> [--list]
#include <nrgltf/nrgltf.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <glTF-Test-Assets-Interactivity checkout> [--list]\n", argv[0]);
        return 2;
    }
    const fs::path root = argv[1];
    const bool list = argc > 2 && std::string(argv[2]) == "--list";

    std::vector<fs::path> files;
    std::error_code error;
    for (fs::recursive_directory_iterator it(root, error), end; !error && it != end; it.increment(error)) {
        if (it->path().filename() == ".git") { it.disable_recursion_pending(); continue; }
        const std::string extension = it->path().extension().string();
        if (it->is_regular_file() && (extension == ".gltf" || extension == ".glb")) { files.push_back(it->path()); }
    }
    if (error || files.empty()) {
        std::fprintf(stderr, "no assets found under %s\n", root.string().c_str());
        return 2;
    }
    std::ranges::sort(files);

    int valid = 0, valid_failed = 0, invalid = 0, invalid_failed = 0, without = 0, unreadable = 0;
    for (const fs::path& file : files) {
        const std::string name = fs::relative(file, root).generic_string();
        const bool must_reject = name.find("/invalid/") != std::string::npos;
        nrgltf_asset* asset = nullptr;
        const nrgltf_result result = nrgltf_asset_load_file(file.string().c_str(), &asset);
        if (result != NRGLTF_SUCCESS) {
            std::printf("UNREADABLE %s: %s\n", name.c_str(), nrgltf_result_string(result));
            ++unreadable;
            continue;
        }
        const nrgltf_interactivity_status status = nrgltf_asset_interactivity_status(asset);
        if (must_reject) {
            ++invalid;
            if (status != NRGLTF_INTERACTIVITY_REJECTED) {
                std::printf("NOT REJECTED %s\n", name.c_str());
                ++invalid_failed;
            } else if (list) {
                std::printf("rejected %s: %s\n", name.c_str(), nrgltf_asset_interactivity_error(asset));
            }
        } else if (status == NRGLTF_INTERACTIVITY_NONE) {
            ++without;
        } else {
            ++valid;
            if (status != NRGLTF_INTERACTIVITY_VALID) {
                std::printf("WRONGLY REJECTED %s: %s\n", name.c_str(), nrgltf_asset_interactivity_error(asset));
                ++valid_failed;
            }
        }
        nrgltf_asset_destroy(asset);
    }

    std::printf("valid graphs accepted: %d/%d\n", valid - valid_failed, valid);
    std::printf("invalid graphs rejected: %d/%d\n", invalid - invalid_failed, invalid);
    std::printf("assets without KHR_interactivity: %d, unreadable: %d\n", without, unreadable);
    return valid_failed == 0 && invalid_failed == 0 && unreadable == 0 && valid > 0 ? 0 : 1;
}
