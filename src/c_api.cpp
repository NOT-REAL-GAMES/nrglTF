// SPDX-License-Identifier: Apache-2.0
#include "nrgltf/nrgltf.h"

#include "graph.hpp"

#include <fstream>
#include <iterator>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>

#define NRGLTF_STRINGIFY_(x) #x
#define NRGLTF_STRINGIFY(x) NRGLTF_STRINGIFY_(x)

struct nrgltf_asset {
    nrgltf_interactivity_status status = NRGLTF_INTERACTIVITY_NONE;
    std::string error;
    nrgltf::Graph graph;
};

namespace {

const nrgltf::Graph* valid_graph(const nrgltf_asset* asset) {
    return asset != nullptr && asset->status == NRGLTF_INTERACTIVITY_VALID ? &asset->graph : nullptr;
}

}  // namespace

extern "C" {

const char* nrgltf_version_string(void) {
    return NRGLTF_STRINGIFY(NRGLTF_VERSION_MAJOR) "." NRGLTF_STRINGIFY(NRGLTF_VERSION_MINOR) "." NRGLTF_STRINGIFY(NRGLTF_VERSION_PATCH);
}

const char* nrgltf_result_string(nrgltf_result result) {
    switch (result) {
        case NRGLTF_SUCCESS: return "success";
        case NRGLTF_ERROR_INVALID_ARGUMENT: return "invalid argument";
        case NRGLTF_ERROR_IO: return "the file could not be read";
        case NRGLTF_ERROR_NOT_GLTF: return "the data is not a glTF asset";
        case NRGLTF_ERROR_OUT_OF_MEMORY: return "out of memory";
    }
    return "unknown result";
}

nrgltf_result nrgltf_asset_load_memory(const void* data, size_t size, nrgltf_asset** asset) {
    if (asset == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    *asset = nullptr;
    if (data == nullptr && size != 0) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    // no exception may cross the C boundary
    try {
        auto loaded = std::make_unique<nrgltf_asset>();
        std::optional<std::string> extension;
        try {
            extension = nrgltf::find_interactivity_extension(nrgltf::gltf_json_of({static_cast<const char*>(data), size}));
        } catch (const std::invalid_argument&) {
            return NRGLTF_ERROR_NOT_GLTF;
        }
        if (extension) {
            try {
                loaded->graph = nrgltf::read_interactivity(*extension);
                loaded->status = NRGLTF_INTERACTIVITY_VALID;
            } catch (const nrgltf::InvalidInteractivity& invalid) {
                loaded->status = NRGLTF_INTERACTIVITY_REJECTED;
                loaded->error = invalid.what();
            }
        }
        *asset = loaded.release();
        return NRGLTF_SUCCESS;
    } catch (const std::bad_alloc&) {
        return NRGLTF_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return NRGLTF_ERROR_NOT_GLTF;
    }
}

nrgltf_result nrgltf_asset_load_file(const char* path, nrgltf_asset** asset) {
    if (asset == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    *asset = nullptr;
    if (path == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    try {
        std::ifstream file(path, std::ios::binary);
        if (!file) { return NRGLTF_ERROR_IO; }
        const std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (file.bad()) { return NRGLTF_ERROR_IO; }
        return nrgltf_asset_load_memory(data.data(), data.size(), asset);
    } catch (const std::bad_alloc&) {
        return NRGLTF_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return NRGLTF_ERROR_IO;
    }
}

void nrgltf_asset_destroy(nrgltf_asset* asset) { delete asset; }

nrgltf_interactivity_status nrgltf_asset_interactivity_status(const nrgltf_asset* asset) {
    return asset != nullptr ? asset->status : NRGLTF_INTERACTIVITY_NONE;
}

const char* nrgltf_asset_interactivity_error(const nrgltf_asset* asset) { return asset != nullptr ? asset->error.c_str() : ""; }

size_t nrgltf_graph_type_count(const nrgltf_asset* asset) { const auto* g = valid_graph(asset); return g ? g->types.size() : 0; }
size_t nrgltf_graph_variable_count(const nrgltf_asset* asset) { const auto* g = valid_graph(asset); return g ? g->variables.size() : 0; }
size_t nrgltf_graph_event_count(const nrgltf_asset* asset) { const auto* g = valid_graph(asset); return g ? g->events.size() : 0; }
size_t nrgltf_graph_declaration_count(const nrgltf_asset* asset) { const auto* g = valid_graph(asset); return g ? g->declarations.size() : 0; }
size_t nrgltf_graph_node_count(const nrgltf_asset* asset) { const auto* g = valid_graph(asset); return g ? g->nodes.size() : 0; }

const char* nrgltf_graph_declaration_operation(const nrgltf_asset* asset, size_t declaration) {
    const auto* g = valid_graph(asset);
    return g != nullptr && declaration < g->declarations.size() ? g->declarations[declaration].op.c_str() : nullptr;
}

const char* nrgltf_graph_declaration_extension(const nrgltf_asset* asset, size_t declaration) {
    const auto* g = valid_graph(asset);
    if (g == nullptr || declaration >= g->declarations.size() || g->declarations[declaration].extension.empty()) { return nullptr; }
    return g->declarations[declaration].extension.c_str();
}

size_t nrgltf_graph_node_declaration(const nrgltf_asset* asset, size_t node) {
    const auto* g = valid_graph(asset);
    return g != nullptr && node < g->nodes.size() ? g->nodes[node].declaration : 0;
}

size_t nrgltf_operation_count(void) { return nrgltf::operations().size(); }

// the table's names are string literals, so their data is null-terminated
const char* nrgltf_operation_name(size_t index) {
    return index < nrgltf::operations().size() ? nrgltf::operations()[index].name.data() : nullptr;
}

const char* nrgltf_operation_extension(size_t index) {
    if (index >= nrgltf::operations().size() || nrgltf::operations()[index].extension.empty()) { return nullptr; }
    return nrgltf::operations()[index].extension.data();
}

}  // extern "C"
