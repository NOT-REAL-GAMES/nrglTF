// SPDX-License-Identifier: Apache-2.0
#include "nrgltf/nrgltf.h"

#include "animation.hpp"
#include "extensions.hpp"
#include "graph.hpp"
#include "runtime.hpp"
#include "scene.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#define NRGLTF_STRINGIFY_(x) #x
#define NRGLTF_STRINGIFY(x) NRGLTF_STRINGIFY_(x)

struct nrgltf_asset {
    nrgltf_interactivity_status status = NRGLTF_INTERACTIVITY_NONE;
    std::string error;
    nrgltf::Graph graph;
    nrgltf::SceneData scene;
    std::vector<nrgltf::Animation> animations;
    std::vector<nrgltf::InputAction> input_actions;
    nrgltf::UiData ui;
    nrgltf::LinkData links;
};

struct nrgltf_runtime {
    explicit nrgltf_runtime(const nrgltf_asset& asset)
        : objects(asset.scene), runtime(asset.graph, &objects, asset.animations, &asset.ui, &asset.links, &shared), locale_count(asset.ui.locales.size()) {}
    nrgltf::Scene objects;
    /** Every shared value of the session so far; declared before the runtime, which fills in its initial values. */
    nrgltf::SharedValues shared;
    nrgltf::Runtime runtime;
    std::size_t locale_count;
    nrgltf::UiHost ui_host;
    nrgltf_ui_callbacks ui_callbacks{};
    nrgltf::SceneHost scene_host;
    nrgltf_scene_callbacks scene_callbacks{};
    nrgltf_event_callback event_callback = nullptr;
    void* event_user = nullptr;
    nrgltf_log_callback log_callback = nullptr;
    void* log_user = nullptr;
    /** Keeps the pointer of the value last returned by nrgltf_runtime_get_variable alive. */
    std::string returned_pointer;
};

namespace {

nrgltf_value to_c(const nrgltf::Value& value) {
    nrgltf_value result{};
    result.type = static_cast<nrgltf_type>(value.kind);
    const std::size_t count = nrgltf::component_count(value.kind);
    for (std::size_t i = 0; i < count; ++i) { result.numbers[i] = value.n[i]; }
    result.pointer = value.pointer ? value.pointer->c_str() : nullptr;
    return result;
}

size_t nrgltf_runtime_input_action_count(const nrgltf_runtime& runtime) {
    const auto count = runtime.objects.get("/extensions/NRG_interactivity_input/actions.length");
    return count && count->as_int() > 0 ? static_cast<size_t>(count->as_int()) : 0;
}

const nrgltf::Graph* valid_graph(const nrgltf_asset* asset) {
    return asset != nullptr && asset->status == NRGLTF_INTERACTIVITY_VALID ? &asset->graph : nullptr;
}

/** A URI with its %XX escapes replaced by the bytes they stand for. */
std::string percent_decoded(std::string_view uri) {
    const auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    std::string text;
    for (std::size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size() && hex(uri[i + 1]) >= 0 && hex(uri[i + 2]) >= 0) {
            text += static_cast<char>(hex(uri[i + 1]) * 16 + hex(uri[i + 2]));
            i += 2;
        } else {
            text += uri[i];
        }
    }
    return text;
}

nrgltf_result load_asset(const void* data, size_t size, nrgltf_asset** asset, const nrgltf::BufferLoader& load_buffer) {
    if (asset == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    *asset = nullptr;
    if (data == nullptr && size != 0) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    // no exception may cross the C boundary
    try {
        auto loaded = std::make_unique<nrgltf_asset>();
        std::optional<std::string> extension;
        try {
            const std::string_view bytes(static_cast<const char*>(data), size);
            const std::string_view json = nrgltf::gltf_json_of(bytes);
            extension = nrgltf::find_interactivity_extension(json);
            loaded->scene = nrgltf::read_scene(json);
            loaded->input_actions = nrgltf::read_input_actions(json);
            loaded->ui = nrgltf::read_ui(json);
            loaded->links = nrgltf::read_links(json);
            loaded->animations = nrgltf::read_animations(json, nrgltf::glb_binary_of(bytes), load_buffer);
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
        case NRGLTF_ERROR_NO_GRAPH: return "the asset has no valid interactivity graph";
        case NRGLTF_ERROR_INTERNAL: return "internal error";
    }
    return "unknown result";
}

nrgltf_result nrgltf_asset_load_memory(const void* data, size_t size, nrgltf_asset** asset) { return load_asset(data, size, asset, {}); }

nrgltf_result nrgltf_asset_load_file(const char* path, nrgltf_asset** asset) {
    if (asset == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    *asset = nullptr;
    if (path == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    try {
        std::ifstream file(path, std::ios::binary);
        if (!file) { return NRGLTF_ERROR_IO; }
        const std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (file.bad()) { return NRGLTF_ERROR_IO; }
        // buffers kept in files of their own are read from beside the asset, and from nowhere else
        const std::filesystem::path directory = std::filesystem::path(path).parent_path();
        const nrgltf::BufferLoader load_buffer = [&](std::string_view uri) -> std::optional<std::string> {
            // checked after decoding, so that an escaped ".." cannot slip through
            const std::string name = percent_decoded(uri);
            if (name.empty() || name.front() == '/' || name.find_first_of(":\\") != std::string::npos || name.find("..") != std::string::npos) {
                return std::nullopt;
            }
            std::ifstream buffer(directory / std::filesystem::path(name), std::ios::binary);
            if (!buffer) { return std::nullopt; }
            return std::string((std::istreambuf_iterator<char>(buffer)), std::istreambuf_iterator<char>());
        };
        return load_asset(data.data(), data.size(), asset, load_buffer);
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

const char* nrgltf_graph_variable_name(const nrgltf_asset* asset, size_t variable) {
    const auto* g = valid_graph(asset);
    if (g == nullptr || variable >= g->variables.size() || g->variables[variable].name.empty()) { return nullptr; }
    return g->variables[variable].name.c_str();
}

const char* nrgltf_graph_event_id(const nrgltf_asset* asset, size_t event) {
    const auto* g = valid_graph(asset);
    if (g == nullptr || event >= g->events.size() || g->events[event].id.empty()) { return nullptr; }
    return g->events[event].id.c_str();
}

nrgltf_result nrgltf_runtime_create(const nrgltf_asset* asset, nrgltf_runtime** runtime) {
    if (runtime == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    *runtime = nullptr;
    if (asset == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    if (valid_graph(asset) == nullptr) { return NRGLTF_ERROR_NO_GRAPH; }
    try {
        auto created = std::make_unique<nrgltf_runtime>(*asset);
        nrgltf_runtime* self = created.get();
        // callbacks may throw nothing: they are C functions
        created->runtime.on_event = [self](const nrgltf::Event& event, std::span<const nrgltf::EventArgument> arguments) {
            if (self->event_callback == nullptr) { return; }
            std::vector<std::string> ids;
            std::vector<const char*> id_pointers;
            std::vector<nrgltf_value> values;
            for (const nrgltf::EventArgument& argument : arguments) { ids.emplace_back(argument.id); values.push_back(to_c(argument.value)); }
            for (const std::string& id : ids) { id_pointers.push_back(id.c_str()); }
            self->event_callback(self->event_user, event.id.c_str(), id_pointers.data(), values.data(), values.size());
        };
        created->runtime.on_log = [self](int severity, std::string_view message) {
            if (self->log_callback != nullptr) { self->log_callback(self->log_user, severity, std::string(message).c_str()); }
        };
        *runtime = created.release();
        return NRGLTF_SUCCESS;
    } catch (const std::bad_alloc&) {
        return NRGLTF_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return NRGLTF_ERROR_INTERNAL;
    }
}

void nrgltf_runtime_destroy(nrgltf_runtime* runtime) { delete runtime; }

void nrgltf_runtime_set_event_callback(nrgltf_runtime* runtime, nrgltf_event_callback callback, void* user) {
    if (runtime != nullptr) { runtime->event_callback = callback; runtime->event_user = user; }
}

void nrgltf_runtime_set_log_callback(nrgltf_runtime* runtime, nrgltf_log_callback callback, void* user) {
    if (runtime != nullptr) { runtime->log_callback = callback; runtime->log_user = user; }
}

nrgltf_result nrgltf_runtime_tick(nrgltf_runtime* runtime, double delta_seconds) {
    if (runtime == nullptr || !(delta_seconds >= 0)) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    try {
        runtime->runtime.tick(delta_seconds);
        return NRGLTF_SUCCESS;
    } catch (const std::bad_alloc&) {
        return NRGLTF_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return NRGLTF_ERROR_INTERNAL;
    }
}

double nrgltf_runtime_time(const nrgltf_runtime* runtime) { return runtime != nullptr ? runtime->runtime.time() : 0.0; }

nrgltf_result nrgltf_runtime_get_variable(nrgltf_runtime* runtime, size_t variable, nrgltf_value* value) {
    if (runtime == nullptr || value == nullptr || variable >= runtime->runtime.variables().size()) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    try {
        const nrgltf::Value& current = runtime->runtime.variables()[variable];
        *value = to_c(current);
        if (current.pointer) {
            runtime->returned_pointer = *current.pointer;
            value->pointer = runtime->returned_pointer.c_str();
        }
        return NRGLTF_SUCCESS;
    } catch (...) {
        return NRGLTF_ERROR_OUT_OF_MEMORY;
    }
}

size_t nrgltf_runtime_scene_node_count(const nrgltf_runtime* runtime) { return runtime != nullptr ? runtime->objects.nodes().size() : 0; }

nrgltf_result nrgltf_runtime_get_scene_node_transform(const nrgltf_runtime* runtime, size_t node, double translation[3], double rotation[4],
                                                      double scale[3]) {
    if (runtime == nullptr || node >= runtime->objects.nodes().size()) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    const nrgltf::NodeTransform& transform = runtime->objects.nodes()[node].transform;
    for (int i = 0; i < 3; ++i) {
        if (translation != nullptr) { translation[i] = transform.translation[i]; }
        if (scale != nullptr) { scale[i] = transform.scale[i]; }
    }
    for (int i = 0; rotation != nullptr && i < 4; ++i) { rotation[i] = transform.rotation[i]; }
    return NRGLTF_SUCCESS;
}

bool nrgltf_runtime_get_property(nrgltf_runtime* runtime, const char* pointer, nrgltf_value* value) {
    if (runtime == nullptr || pointer == nullptr || value == nullptr) { return false; }
    try {
        const auto found = runtime->objects.get(pointer);
        if (!found) { return false; }
        *value = to_c(*found);
        if (found->pointer) {
            runtime->returned_pointer = *found->pointer;
            value->pointer = runtime->returned_pointer.c_str();
        }
        return true;
    } catch (...) {
        return false;
    }
}

void nrgltf_runtime_set_active_camera(nrgltf_runtime* runtime, const nrgltf_camera* camera) {
    if (runtime == nullptr) { return; }
    if (camera == nullptr) { runtime->objects.set_active_camera(std::nullopt); return; }
    nrgltf::ActiveCamera active;
    for (int i = 0; i < 3; ++i) { active.position[i] = camera->position[i]; }
    for (int i = 0; i < 4; ++i) { active.rotation[i] = camera->rotation[i]; }
    active.orthographic = camera->orthographic;
    active.first = camera->orthographic ? camera->xmag : camera->aspect_ratio;
    active.second = camera->orthographic ? camera->ymag : camera->yfov;
    active.znear = camera->znear;
    active.zfar = camera->zfar;
    runtime->objects.set_active_camera(active);
}

bool nrgltf_runtime_get_scene_camera(const nrgltf_runtime* runtime, double aspect_ratio, nrgltf_camera* camera) {
    if (runtime == nullptr || camera == nullptr || !runtime->objects.data().camera_node) { return false; }
    const auto found = runtime->objects.camera_of_node(*runtime->objects.data().camera_node, aspect_ratio);
    if (!found) { return false; }
    *camera = nrgltf_camera{};
    for (int i = 0; i < 3; ++i) { camera->position[i] = found->position[i]; }
    for (int i = 0; i < 4; ++i) { camera->rotation[i] = found->rotation[i]; }
    camera->orthographic = found->orthographic;
    (found->orthographic ? camera->xmag : camera->aspect_ratio) = found->first;
    (found->orthographic ? camera->ymag : camera->yfov) = found->second;
    camera->znear = found->znear;
    camera->zfar = found->zfar;
    return true;
}

nrgltf_result nrgltf_runtime_send_event(nrgltf_runtime* runtime, const char* event_id, const char* const* value_ids, const nrgltf_value* values,
                                       size_t value_count) {
    if (runtime == nullptr || event_id == nullptr || (value_count != 0 && (value_ids == nullptr || values == nullptr))) {
        return NRGLTF_ERROR_INVALID_ARGUMENT;
    }
    try {
        std::vector<nrgltf::EventArgument> arguments;
        for (size_t i = 0; i < value_count; ++i) {
            if (value_ids[i] == nullptr || values[i].type < NRGLTF_TYPE_BOOL || values[i].type > NRGLTF_TYPE_REF) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
            nrgltf::Value value;
            value.kind = static_cast<nrgltf::TypeKind>(values[i].type);
            const std::size_t count = nrgltf::component_count(value.kind);
            for (std::size_t c = 0; c < count; ++c) { value.n[c] = values[i].numbers[c]; }
            if (value.kind == nrgltf::TypeKind::Ref && values[i].pointer != nullptr) { value.pointer = values[i].pointer; }
            arguments.push_back({value_ids[i], std::move(value)});
        }
        return runtime->runtime.send_event(event_id, arguments) ? NRGLTF_SUCCESS : NRGLTF_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) {
        return NRGLTF_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return NRGLTF_ERROR_INTERNAL;
    }
}

size_t nrgltf_asset_input_action_count(const nrgltf_asset* asset) { return asset != nullptr ? asset->input_actions.size() : 0; }

const char* nrgltf_asset_input_action_name(const nrgltf_asset* asset, size_t action) {
    return asset != nullptr && action < asset->input_actions.size() ? asset->input_actions[action].name.c_str() : nullptr;
}

nrgltf_input_kind nrgltf_asset_input_action_kind(const nrgltf_asset* asset, size_t action) {
    if (asset == nullptr || action >= asset->input_actions.size()) { return NRGLTF_INPUT_BUTTON; }
    return static_cast<nrgltf_input_kind>(asset->input_actions[action].kind);
}

const char* nrgltf_asset_input_action_hint(const nrgltf_asset* asset, size_t action) {
    if (asset == nullptr || action >= asset->input_actions.size() || asset->input_actions[action].hint.empty()) { return nullptr; }
    return asset->input_actions[action].hint.c_str();
}

nrgltf_result nrgltf_runtime_set_input(nrgltf_runtime* runtime, size_t action, int controller, bool pressed, double x, double y) {
    if (runtime == nullptr || action >= nrgltf_runtime_input_action_count(*runtime)) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    try {
        runtime->runtime.set_input(action, controller, pressed, x, y);
        return NRGLTF_SUCCESS;
    } catch (const std::bad_alloc&) {
        return NRGLTF_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return NRGLTF_ERROR_INTERNAL;
    }
}

size_t nrgltf_asset_locale_count(const nrgltf_asset* asset) { return asset != nullptr ? asset->ui.locales.size() : 0; }

const char* nrgltf_asset_locale(const nrgltf_asset* asset, size_t locale) {
    return asset != nullptr && locale < asset->ui.locales.size() ? asset->ui.locales[locale].c_str() : nullptr;
}

size_t nrgltf_asset_string_count(const nrgltf_asset* asset) { return asset != nullptr ? asset->ui.strings.size() : 0; }

const char* nrgltf_asset_string(const nrgltf_asset* asset, size_t string, size_t locale) {
    if (asset == nullptr || string >= asset->ui.strings.size()) { return nullptr; }
    const std::vector<std::string>& texts = asset->ui.strings[string];
    if (texts.empty()) { return ""; }
    // a text that is missing in the asked locale, or a locale the asset does not have, falls back to the first
    return locale < texts.size() && !texts[locale].empty() ? texts[locale].c_str() : texts.front().c_str();
}

size_t nrgltf_asset_speaker_count(const nrgltf_asset* asset) { return asset != nullptr ? asset->ui.speakers.size() : 0; }

int nrgltf_asset_speaker_name(const nrgltf_asset* asset, size_t speaker) {
    return asset != nullptr && speaker < asset->ui.speakers.size() ? asset->ui.speakers[speaker].name : -1;
}

int nrgltf_asset_speaker_node(const nrgltf_asset* asset, size_t speaker) {
    return asset != nullptr && speaker < asset->ui.speakers.size() ? asset->ui.speakers[speaker].node : -1;
}

void nrgltf_runtime_set_ui_callbacks(nrgltf_runtime* runtime, const nrgltf_ui_callbacks* callbacks) {
    if (runtime == nullptr) { return; }
    runtime->ui_callbacks = callbacks != nullptr ? *callbacks : nrgltf_ui_callbacks{};
    nrgltf_runtime* self = runtime;
    const nrgltf_ui_callbacks& given = runtime->ui_callbacks;
    nrgltf::UiHost host;
    // a missing function stays empty, which the runtime reads as "cannot be shown"
    if (given.show_line != nullptr) {
        host.show_line = [self](const nrgltf::LineRequest& request) {
            const nrgltf_line line = {request.text, request.speaker, request.duration};
            self->ui_callbacks.show_line(self->ui_callbacks.user, &line);
        };
    }
    if (given.hide_line != nullptr) { host.hide_line = [self] { self->ui_callbacks.hide_line(self->ui_callbacks.user); }; }
    if (given.show_choices != nullptr) {
        host.show_choices = [self](const nrgltf::ChoicesRequest& request) {
            nrgltf_choices choices{};
            choices.prompt = request.prompt;
            for (int slot = 0; slot < 4; ++slot) { choices.text[slot] = request.text[slot]; choices.enabled[slot] = request.enabled[slot]; }
            choices.timeout = request.timeout;
            self->ui_callbacks.show_choices(self->ui_callbacks.user, &choices);
        };
    }
    if (given.hide_choices != nullptr) { host.hide_choices = [self] { self->ui_callbacks.hide_choices(self->ui_callbacks.user); }; }
    if (given.show_prompt != nullptr) {
        host.show_prompt = [self](int node, int text, int action) { self->ui_callbacks.show_prompt(self->ui_callbacks.user, node, text, action); };
    }
    if (given.hide_prompt != nullptr) { host.hide_prompt = [self](int node) { self->ui_callbacks.hide_prompt(self->ui_callbacks.user, node); }; }
    runtime->ui_host = std::move(host);
    runtime->runtime.ui_host = callbacks != nullptr ? &runtime->ui_host : nullptr;
}

nrgltf_result nrgltf_runtime_dismiss_line(nrgltf_runtime* runtime) {
    if (runtime == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    try {
        return runtime->runtime.dismiss_line() ? NRGLTF_SUCCESS : NRGLTF_ERROR_INVALID_ARGUMENT;
    } catch (...) {
        return NRGLTF_ERROR_OUT_OF_MEMORY;
    }
}

nrgltf_result nrgltf_runtime_choose(nrgltf_runtime* runtime, int option) {
    if (runtime == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    try {
        return runtime->runtime.choose(option) ? NRGLTF_SUCCESS : NRGLTF_ERROR_INVALID_ARGUMENT;
    } catch (...) {
        return NRGLTF_ERROR_OUT_OF_MEMORY;
    }
}

void nrgltf_runtime_set_locale(nrgltf_runtime* runtime, size_t locale) {
    if (runtime != nullptr && locale < runtime->locale_count) { runtime->runtime.locale = static_cast<int>(locale); }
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

size_t nrgltf_asset_linked_asset_count(const nrgltf_asset* asset) { return asset != nullptr ? asset->links.assets.size() : 0; }

const char* nrgltf_asset_linked_asset_uri(const nrgltf_asset* asset, size_t linked_asset) {
    if (asset == nullptr || linked_asset >= asset->links.assets.size() || !asset->links.assets[linked_asset].usable) { return nullptr; }
    return asset->links.assets[linked_asset].uri.c_str();
}

const char* nrgltf_asset_linked_asset_name(const nrgltf_asset* asset, size_t linked_asset) {
    if (asset == nullptr || linked_asset >= asset->links.assets.size() || asset->links.assets[linked_asset].name.empty()) { return nullptr; }
    return asset->links.assets[linked_asset].name.c_str();
}

void nrgltf_runtime_set_scene_callbacks(nrgltf_runtime* runtime, const nrgltf_scene_callbacks* callbacks) {
    if (runtime == nullptr) { return; }
    runtime->scene_callbacks = callbacks != nullptr ? *callbacks : nrgltf_scene_callbacks{};
    nrgltf_runtime* self = runtime;
    nrgltf::SceneHost host;
    if (runtime->scene_callbacks.load_asset != nullptr) {
        host.load_asset = [self](int asset) { self->scene_callbacks.load_asset(self->scene_callbacks.user, static_cast<size_t>(asset)); };
    }
    if (runtime->scene_callbacks.switch_asset != nullptr) {
        host.switch_asset = [self](int asset) { self->scene_callbacks.switch_asset(self->scene_callbacks.user, static_cast<size_t>(asset)); };
    }
    runtime->scene_host = std::move(host);
    runtime->runtime.scene_host = callbacks != nullptr ? &runtime->scene_host : nullptr;
}

nrgltf_result nrgltf_runtime_asset_loaded(nrgltf_runtime* runtime, size_t linked_asset, bool success) {
    if (runtime == nullptr || linked_asset > 0x7fffffff) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    try {
        return runtime->runtime.asset_loaded(static_cast<int>(linked_asset), success) ? NRGLTF_SUCCESS : NRGLTF_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) {
        return NRGLTF_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return NRGLTF_ERROR_INTERNAL;
    }
}

int nrgltf_runtime_switch_target(const nrgltf_runtime* runtime) { return runtime != nullptr ? runtime->runtime.switched_to() : -1; }

nrgltf_result nrgltf_runtime_get_shared(const nrgltf_runtime* runtime, const char* name, nrgltf_value* value) {
    if (runtime == nullptr || name == nullptr || value == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    const nrgltf::Value* found = runtime->runtime.shared_value(name);
    if (found == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    *value = to_c(*found);
    return NRGLTF_SUCCESS;
}

nrgltf_result nrgltf_runtime_set_shared(nrgltf_runtime* runtime, const char* name, const nrgltf_value* value) {
    if (runtime == nullptr || name == nullptr || value == nullptr || value->type < NRGLTF_TYPE_BOOL || value->type >= NRGLTF_TYPE_REF) {
        return NRGLTF_ERROR_INVALID_ARGUMENT;
    }
    try {
        nrgltf::Value converted;
        converted.kind = static_cast<nrgltf::TypeKind>(value->type);
        const std::size_t count = nrgltf::component_count(converted.kind);
        for (std::size_t c = 0; c < count; ++c) { converted.n[c] = value->numbers[c]; }
        // keep what a graph could have written: a bool is 0 or 1, an int a whole number within 32 bits
        if (converted.kind == nrgltf::TypeKind::Bool) { converted.n[0] = converted.n[0] != 0.0 ? 1.0 : 0.0; }
        if (converted.kind == nrgltf::TypeKind::Int
            && !(converted.n[0] >= -2147483648.0 && converted.n[0] <= 2147483647.0 && converted.n[0] == std::trunc(converted.n[0]))) {
            return NRGLTF_ERROR_INVALID_ARGUMENT;
        }
        return runtime->runtime.set_shared_value(name, converted) ? NRGLTF_SUCCESS : NRGLTF_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) {
        return NRGLTF_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return NRGLTF_ERROR_INTERNAL;
    }
}

nrgltf_result nrgltf_runtime_adopt_shared(nrgltf_runtime* runtime, const nrgltf_runtime* from) {
    if (runtime == nullptr || from == nullptr) { return NRGLTF_ERROR_INVALID_ARGUMENT; }
    if (runtime == from) { return NRGLTF_SUCCESS; }
    try {
        for (const auto& [key, value] : from->shared) { runtime->shared[key] = value; }
        return NRGLTF_SUCCESS;
    } catch (const std::bad_alloc&) {
        return NRGLTF_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return NRGLTF_ERROR_INTERNAL;
    }
}

}  // extern "C"
