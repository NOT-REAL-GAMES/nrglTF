// SPDX-License-Identifier: Apache-2.0
#include "scene.hpp"

#include "math_ops.hpp"

#include <simdjson.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <span>
#include <utility>

namespace nrgltf {

namespace {

/** A whole number written as JSON pointers write array indices: "0" or digits without a leading zero. */
std::optional<std::size_t> parse_index(std::string_view digits) {
    if (digits.empty() || (digits.size() > 1 && digits[0] == '0')) { return std::nullopt; }
    std::size_t index = 0;
    const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), index);
    if (parsed.ec != std::errc() || parsed.ptr != digits.data() + digits.size()) { return std::nullopt; }
    return index;
}

template <std::size_t N>
bool read_numbers(simdjson::dom::element node, std::string_view key, std::array<double, N>& out) {
    simdjson::dom::array array;
    if (node[key].get(array) != simdjson::SUCCESS || array.size() != N) { return false; }
    std::array<double, N> values{};
    std::size_t i = 0;
    for (const simdjson::dom::element item : array) {
        if (item.get(values[i++]) != simdjson::SUCCESS) { return false; }
    }
    out = values;
    return true;
}

std::optional<std::uint32_t> read_index(simdjson::dom::element node, std::string_view key) {
    std::uint64_t index = 0;
    if (node[key].get(index) != simdjson::SUCCESS || index > 0xffffffffu) { return std::nullopt; }
    return static_cast<std::uint32_t>(index);
}

/** The column-major matrix of a translation, rotation and scale. */
std::array<double, 16> compose(const NodeTransform& transform) {
    const auto& q = transform.rotation;
    const auto& s = transform.scale;
    const auto& t = transform.translation;
    const double x2 = q[0] + q[0], y2 = q[1] + q[1], z2 = q[2] + q[2];
    const double xx = q[0] * x2, yx = q[1] * x2, yy = q[1] * y2, zx = q[2] * x2, zy = q[2] * y2, zz = q[2] * z2;
    const double wx = q[3] * x2, wy = q[3] * y2, wz = q[3] * z2;
    return {(1 - yy - zz) * s[0], (yx + wz) * s[0], (zx - wy) * s[0], 0,
            (yx - wz) * s[1], (1 - xx - zz) * s[1], (zy + wx) * s[1], 0,
            (zx + wy) * s[2], (zy - wx) * s[2], (1 - xx - yy) * s[2], 0,
            t[0], t[1], t[2], 1};
}

std::array<double, 16> multiply(const std::array<double, 16>& a, const std::array<double, 16>& b) {
    std::array<double, 16> out{};
    for (std::size_t c = 0; c < 4; ++c) {
        for (std::size_t r = 0; r < 4; ++r) {
            double sum = 0;
            for (std::size_t k = 0; k < 4; ++k) { sum += a[k * 4 + r] * b[c * 4 + k]; }
            out[c * 4 + r] = sum;
        }
    }
    return out;
}

Value matrix_value(const std::array<double, 16>& matrix) {
    Value value;
    value.kind = TypeKind::Float4x4;
    value.n = matrix;
    return value;
}

template <std::size_t N>
Value vector_value(const std::array<double, N>& numbers) {
    Value value;
    value.kind = N == 4 ? TypeKind::Float4 : TypeKind::Float3;
    for (std::size_t i = 0; i < N; ++i) { value.n[i] = numbers[i]; }
    return value;
}

Value ref_value(std::string_view array, const std::optional<std::uint32_t>& index) {
    return Value::of_ref(index ? std::optional<std::string>(std::format("/{}/{}", array, *index)) : std::nullopt);
}

using simdjson::dom::element;

/** The member at a "/"-separated path of object keys, if every step exists. */
std::optional<element> find(element from, std::string_view path) {
    element at = from;
    while (!path.empty()) {
        const std::size_t slash = path.find('/');
        if (at.at_key(path.substr(0, slash)).get(at) != simdjson::SUCCESS) { return std::nullopt; }
        path = slash == std::string_view::npos ? std::string_view() : path.substr(slash + 1);
    }
    return at;
}

/** The elements of an array member; empty when the member is missing or not an array. */
std::vector<element> array_of(element from, std::string_view key) {
    std::vector<element> elements;
    simdjson::dom::array array;
    if (from.at_key(key).get(array) == simdjson::SUCCESS) { elements.assign(array.begin(), array.end()); }
    return elements;
}

/** A JSON number, bool or number array as a value of the given type, or nullopt when it does not fit. */
std::optional<Value> value_of(element json, TypeKind kind) {
    Value value;
    value.kind = kind;
    if (kind == TypeKind::Bool) {
        bool flag = false;
        if (json.get(flag) != simdjson::SUCCESS) { return std::nullopt; }
        return Value::of_bool(flag);
    }
    const std::size_t count = component_count(kind);
    if (count == 1) {
        if (json.get(value.n[0]) != simdjson::SUCCESS) { return std::nullopt; }
        return value;
    }
    simdjson::dom::array numbers;
    if (json.get(numbers) != simdjson::SUCCESS || numbers.size() != count) { return std::nullopt; }
    std::size_t i = 0;
    for (const element number : numbers) {
        if (number.get(value.n[i++]) != simdjson::SUCCESS) { return std::nullopt; }
    }
    return value;
}

Value numbers_value(TypeKind kind, std::initializer_list<double> numbers) {
    Value value;
    value.kind = kind;
    std::copy(numbers.begin(), numbers.end(), value.n.begin());
    return value;
}

struct MaterialProperty {
    std::string_view path;
    TypeKind kind;
    bool read_only;
    std::string_view extension, required_parent;
    std::size_t count;
    double fallback[4];
};

constexpr MaterialProperty kMaterialProperties[] = {
#include "material_properties.inc"
};

/** The extensions whose data this library reads or exposes. */
constexpr std::string_view kSupportedExtensions[] = {
    "KHR_interactivity", "KHR_lights_punctual", "KHR_texture_transform", "KHR_node_visibility", "KHR_node_selectability",
    "KHR_node_hoverability", "KHR_materials_anisotropy", "KHR_materials_clearcoat", "KHR_materials_dispersion",
    "KHR_materials_emissive_strength", "KHR_materials_ior", "KHR_materials_iridescence", "KHR_materials_sheen",
    "KHR_materials_specular", "KHR_materials_transmission", "KHR_materials_volume", "NRG_interactivity_input",
    "NRG_interactivity_ui", "NRG_interactivity_scene",
};

/** Adds the texture transform properties of every texture reference at or below `json`. */
void add_texture_transforms(SceneData& scene, element json, const std::string& pointer, bool is_texture) {
    simdjson::dom::object object;
    if (json.get(object) != simdjson::SUCCESS) { return; }
    if (is_texture) {
        const std::string base = pointer + "/extensions/KHR_texture_transform/";
        const auto given = [&](std::string_view name, TypeKind kind, Value fallback) {
            const auto found = find(json, std::string("extensions/KHR_texture_transform/") + std::string(name));
            const auto value = found ? value_of(*found, kind) : std::nullopt;
            scene.properties[base + std::string(name)] = {value ? *value : fallback, false};
        };
        given("offset", TypeKind::Float2, numbers_value(TypeKind::Float2, {0, 0}));
        given("scale", TypeKind::Float2, numbers_value(TypeKind::Float2, {1, 1}));
        given("rotation", TypeKind::Float, Value::of_float(0));
    }
    for (const auto member : object) {
        if (member.key == "extras") { continue; }
        add_texture_transforms(scene, member.value, pointer + "/" + std::string(member.key), member.key.ends_with("Texture"));
    }
}

}  // namespace

SceneData read_scene(std::string_view gltf_json) {
    SceneData scene;
    simdjson::dom::parser parser;
    element root;
    if (parser.parse(simdjson::padded_string(gltf_json)).get(root) != simdjson::SUCCESS || !root.is_object()) { return scene; }
    auto& properties = scene.properties;
    const auto constant = [&](std::string pointer, Value value) { properties[std::move(pointer)] = {std::move(value), true}; };
    const auto int_of = [](std::size_t count) { return Value::of_int(static_cast<std::int32_t>(count)); };
    const auto ref = [](std::string pointer) { return Value::of_ref(std::move(pointer)); };

    // ---- meshes, with the morph target weights their nodes start from ----
    const std::vector<element> meshes = array_of(root, "meshes");
    std::vector<std::vector<double>> mesh_weights;
    for (const element mesh : meshes) {
        const std::string base = std::format("/meshes/{}", mesh_weights.size());
        const std::vector<element> primitives = array_of(mesh, "primitives");
        constant(base, ref(base));
        constant(base + "/primitives.length", int_of(primitives.size()));
        std::size_t targets = 0, index = 0;
        for (const element primitive : primitives) {
            const std::string at = std::format("{}/primitives/{}", base, index++);
            constant(at, ref(at));
            if (const auto material = read_index(primitive, "material")) { constant(at + "/material", ref_value("materials", material)); }
            targets = std::max(targets, array_of(primitive, "targets").size());
        }
        std::vector<double> weights(targets, 0.0);
        std::size_t i = 0;
        for (const element weight : array_of(mesh, "weights")) {
            if (i < weights.size() && weight.get(weights[i]) != simdjson::SUCCESS) { weights[i] = 0; }
            ++i;
        }
        mesh_weights.push_back(std::move(weights));
    }

    // ---- nodes ----
    const std::vector<element> array = array_of(root, "nodes");
    static const PureFunction decompose = find_pure_function("math/matDecompose");
    for (const element json : array) {
        SceneNode node;
        NodeTransform& transform = node.transform;
        std::array<double, 16> matrix{};
        if (read_numbers(json, "matrix", matrix)) {
            Value in[1] = {matrix_value(matrix)};
            // outputs in table order: translation, rotation, scale
            Value out[3];
            decompose(std::span<const Value>(in), std::span<Value>(out));
            for (std::size_t i = 0; i < 3; ++i) { transform.translation[i] = out[0].n[i]; transform.scale[i] = out[2].n[i]; }
            for (std::size_t i = 0; i < 4; ++i) { transform.rotation[i] = out[1].n[i]; }
        } else {
            read_numbers(json, "translation", transform.translation);
            read_numbers(json, "rotation", transform.rotation);
            read_numbers(json, "scale", transform.scale);
        }
        node.mesh = read_index(json, "mesh");
        node.camera = read_index(json, "camera");
        node.skin = read_index(json, "skin");
        for (const element child : array_of(json, "children")) {
            std::uint64_t index = 0;
            if (child.get(index) == simdjson::SUCCESS && index < array.size()) { node.children.push_back(static_cast<std::uint32_t>(index)); }
        }
        if (node.mesh && *node.mesh < mesh_weights.size() && !mesh_weights[*node.mesh].empty()) {
            node.weights = mesh_weights[*node.mesh];
            std::size_t i = 0;
            for (const element weight : array_of(json, "weights")) {
                if (i < node.weights.size() && weight.get(node.weights[i]) != simdjson::SUCCESS) { node.weights[i] = 0; }
                ++i;
            }
        }

        const std::string base = std::format("/nodes/{}", scene.nodes.size());
        constant(base, ref(base));
        // interaction flags exist where the node carries their extension; each defaults to true
        static constexpr std::pair<std::string_view, std::string_view> kFlags[] = {
            {"KHR_node_visibility", "visible"}, {"KHR_node_selectability", "selectable"}, {"KHR_node_hoverability", "hoverable"}};
        for (const auto& [extension, name] : kFlags) {
            const auto object = find(json, std::string("extensions/") + std::string(extension));
            if (!object) { continue; }
            bool flag = true;
            if (object->at_key(name).get(flag) != simdjson::SUCCESS) { flag = true; }
            properties[std::format("{}/extensions/{}/{}", base, extension, name)] = {Value::of_bool(flag), false};
        }
        if (const auto light = find(json, "extensions/KHR_lights_punctual")) {
            if (const auto index = read_index(*light, "light")) {
                constant(base + "/extensions/KHR_lights_punctual/light", ref_value("extensions/KHR_lights_punctual/lights", index));
            }
        }
        scene.nodes.push_back(std::move(node));
    }
    for (std::uint32_t index = 0; index < scene.nodes.size(); ++index) {
        for (const std::uint32_t child : scene.nodes[index].children) {
            // a node has one parent; a second claim, or a node naming itself, is ignored
            if (child != index && !scene.nodes[child].parent) { scene.nodes[child].parent = index; }
        }
    }

    // ---- scenes ----
    const std::vector<element> scenes = array_of(root, "scenes");
    const std::uint32_t default_scene = read_index(root, "scene").value_or(0);
    {
        std::size_t index = 0;
        for (const element json : scenes) {
            const std::string base = std::format("/scenes/{}", index);
            const std::vector<element> roots = array_of(json, "nodes");
            constant(base, ref(base));
            constant(base + "/nodes.length", int_of(roots.size()));
            std::size_t i = 0;
            std::vector<std::uint32_t> pending;
            for (const element node : roots) {
                std::uint64_t node_index = 0;
                if (node.get(node_index) != simdjson::SUCCESS) { node_index = 0; }
                constant(std::format("{}/nodes/{}", base, i++), ref(std::format("/nodes/{}", node_index)));
                if (node_index < scene.nodes.size()) { pending.push_back(static_cast<std::uint32_t>(node_index)); }
            }
            if (index++ != default_scene) { continue; }
            // depth first, in file order; the visit limit guards against a cycle in a malformed file
            std::reverse(pending.begin(), pending.end());
            for (std::size_t visits = 0; !pending.empty() && visits <= scene.nodes.size(); ++visits) {
                const std::uint32_t node = pending.back();
                pending.pop_back();
                if (scene.nodes[node].camera) { scene.camera_node = node; break; }
                pending.insert(pending.end(), scene.nodes[node].children.rbegin(), scene.nodes[node].children.rend());
            }
        }
        if (default_scene < scenes.size()) { constant("/scene", ref(std::format("/scenes/{}", default_scene))); }
    }

    // ---- materials ----
    const std::vector<element> materials = array_of(root, "materials");
    {
        std::size_t index = 0;
        for (const element material : materials) {
            const std::string base = std::format("/materials/{}", index++);
            constant(base, ref(base));
            for (const MaterialProperty& property : kMaterialProperties) {
                if (!property.extension.empty() && !find(material, std::string("extensions/") + std::string(property.extension))) { continue; }
                if (!property.required_parent.empty() && !find(material, property.required_parent)) { continue; }
                Value fallback;
                fallback.kind = property.kind;
                std::copy_n(property.fallback, property.count, fallback.n.begin());
                const auto found = find(material, property.path);
                const auto value = found ? value_of(*found, property.kind) : std::nullopt;
                properties[base + "/" + std::string(property.path)] = {value ? *value : fallback, property.read_only};
            }
            add_texture_transforms(scene, material, base, false);
        }
    }

    // ---- cameras: a property exists where the file gives it ----
    const std::vector<element> cameras = array_of(root, "cameras");
    {
        std::size_t index = 0;
        for (const element camera : cameras) {
            const std::string base = std::format("/cameras/{}", index++);
            constant(base, ref(base));
            for (const std::string_view name : {"perspective/aspectRatio", "perspective/yfov", "perspective/zfar", "perspective/znear",
                                                "orthographic/xmag", "orthographic/ymag", "orthographic/zfar", "orthographic/znear"}) {
                const auto found = find(camera, name);
                if (const auto value = found ? value_of(*found, TypeKind::Float) : std::nullopt) {
                    properties[base + "/" + std::string(name)] = {*value, false};
                }
            }
        }
    }

    // ---- skins ----
    const std::vector<element> skins = array_of(root, "skins");
    {
        std::size_t index = 0;
        for (const element skin : skins) {
            const std::string base = std::format("/skins/{}", index++);
            const std::vector<element> joints = array_of(skin, "joints");
            constant(base, ref(base));
            constant(base + "/joints.length", int_of(joints.size()));
            std::size_t i = 0;
            for (const element joint : joints) {
                std::uint64_t node = 0;
                if (joint.get(node) != simdjson::SUCCESS) { node = 0; }
                constant(std::format("{}/joints/{}", base, i++), ref(std::format("/nodes/{}", node)));
            }
            if (const auto skeleton = read_index(skin, "skeleton")) { constant(base + "/skeleton", ref_value("nodes", skeleton)); }
        }
    }

    // ---- punctual lights ----
    {
        const auto extension = find(root, "extensions/KHR_lights_punctual");
        const std::vector<element> lights = extension ? array_of(*extension, "lights") : std::vector<element>();
        const std::string list = "/extensions/KHR_lights_punctual/lights";
        constant(list + ".length", int_of(lights.size()));
        std::size_t index = 0;
        for (const element light : lights) {
            const std::string base = std::format("{}/{}", list, index++);
            const auto given = [&](std::string_view name, TypeKind kind, Value fallback) {
                const auto found = find(light, name);
                const auto value = found ? value_of(*found, kind) : std::nullopt;
                properties[base + "/" + std::string(name)] = {value ? *value : fallback, false};
            };
            constant(base, ref(base));
            given("color", TypeKind::Float3, numbers_value(TypeKind::Float3, {1, 1, 1}));
            given("intensity", TypeKind::Float, Value::of_float(1));
            given("range", TypeKind::Float, Value::of_float(std::numeric_limits<double>::infinity()));
            std::string_view type;
            if ((light["type"].get(type) == simdjson::SUCCESS && type == "spot") || find(light, "spot")) {
                given("spot/innerConeAngle", TypeKind::Float, Value::of_float(0));
                given("spot/outerConeAngle", TypeKind::Float, Value::of_float(0.7853981633974483));
            }
        }
    }

    // ---- input actions: whether each one is listened to is the graph's to change ----
    if (const auto input = find(root, "extensions/NRG_interactivity_input")) {
        const std::vector<element> actions = array_of(*input, "actions");
        const std::string list = "/extensions/NRG_interactivity_input/actions";
        constant(list + ".length", int_of(actions.size()));
        std::size_t index = 0;
        for (const element action : actions) {
            bool enabled = true;
            if (action["enabled"].get(enabled) != simdjson::SUCCESS) { enabled = true; }
            properties[std::format("{}/{}/enabled", list, index++)] = {Value::of_bool(enabled), false};
        }
    }

    // ---- array lengths ----
    constant("/animations.length", int_of(array_of(root, "animations").size()));
    constant("/cameras.length", int_of(cameras.size()));
    constant("/materials.length", int_of(materials.size()));
    constant("/meshes.length", int_of(meshes.size()));
    constant("/nodes.length", int_of(scene.nodes.size()));
    constant("/scenes.length", int_of(scenes.size()));
    constant("/skins.length", int_of(skins.size()));

    // ---- what the asset is and what this library can do with it ----
    {
        const std::string capabilities = "/extensions/KHR_interactivity/";
        int major = 2, minor = 0;
        std::string_view version;
        if (const auto asset = find(root, "asset"); asset && asset->at_key("version").get(version) == simdjson::SUCCESS) {
            const std::size_t dot = version.find('.');
            const auto number = [](std::string_view digits, int fallback) {
                int parsed = 0;
                const auto result = std::from_chars(digits.data(), digits.data() + digits.size(), parsed);
                return result.ec == std::errc() && result.ptr != digits.data() ? parsed : fallback;
            };
            major = number(version.substr(0, dot), 2);
            minor = dot == std::string_view::npos ? 0 : number(version.substr(dot + 1), 0);
        }
        constant(capabilities + "asset/majorVersion", Value::of_int(major));
        constant(capabilities + "asset/minorVersion", Value::of_int(minor));
        // an extension the file uses and this library knows reads as enabled; any other does not resolve
        for (const element used : array_of(root, "extensionsUsed")) {
            std::string_view name;
            if (used.get(name) == simdjson::SUCCESS && std::ranges::find(kSupportedExtensions, name) != std::end(kSupportedExtensions)) {
                constant(std::format("{}asset/extensions/{}/enabled", capabilities, name), Value::of_bool(true));
            }
        }
        // nothing here is capped, which the specification has reported as the largest int
        for (const std::string_view limit : {"maxActiveAnimations", "maxActiveDelays", "maxActivePropertyInterpolations", "maxActiveVariableInterpolations"}) {
            constant(capabilities + "limits/" + std::string(limit), Value::of_int(2147483647));
        }
    }
    return scene;
}

std::array<double, 16> Scene::global_matrix(const SceneNode& node) const {
    std::array<double, 16> matrix = compose(node.transform);
    // the step limit guards against a cycle in a malformed file
    std::size_t steps = 0;
    for (auto parent = node.parent; parent && steps < data_.nodes.size(); parent = data_.nodes[*parent].parent, ++steps) {
        matrix = multiply(compose(data_.nodes[*parent].transform), matrix);
    }
    return matrix;
}

std::optional<ActiveCamera> Scene::camera_of_node(std::uint32_t index, double aspect_ratio) const {
    if (index >= data_.nodes.size() || !data_.nodes[index].camera) { return std::nullopt; }
    const std::string base = std::format("/cameras/{}/", *data_.nodes[index].camera);
    const auto number = [&](std::string_view name, double fallback) {
        const auto found = data_.properties.find(base + std::string(name));
        return found != data_.properties.end() ? found->second.value.as_float() : fallback;
    };
    ActiveCamera camera;
    const std::array<double, 16> matrix = global_matrix(data_.nodes[index]);
    camera.position = {matrix[12], matrix[13], matrix[14]};
    // the rotation of the global matrix, with its scale divided out
    static const PureFunction decompose = find_pure_function("math/matDecompose");
    Value in[1] = {matrix_value(matrix)};
    Value out[3];
    decompose(std::span<const Value>(in), std::span<Value>(out));
    for (std::size_t i = 0; i < 4; ++i) { camera.rotation[i] = out[1].n[i]; }
    const double nan = std::numeric_limits<double>::quiet_NaN();
    if (data_.properties.contains(base + "orthographic/xmag")) {
        camera.orthographic = true;
        camera.first = number("orthographic/xmag", nan);
        camera.second = number("orthographic/ymag", nan);
        camera.znear = number("orthographic/znear", nan);
        camera.zfar = number("orthographic/zfar", nan);
    } else {
        camera.first = number("perspective/aspectRatio", aspect_ratio);
        camera.second = number("perspective/yfov", nan);
        camera.znear = number("perspective/znear", nan);
        camera.zfar = number("perspective/zfar", std::numeric_limits<double>::infinity());
    }
    return camera;
}

namespace {

/** Splits "/nodes/N/rest" into N and "rest"; nullopt for any other pointer. */
std::optional<std::pair<std::size_t, std::string_view>> node_property(std::string_view pointer, std::size_t node_count) {
    constexpr std::string_view prefix = "/nodes/";
    if (!pointer.starts_with(prefix)) { return std::nullopt; }
    pointer.remove_prefix(prefix.size());
    const std::size_t slash = pointer.find('/');
    if (slash == std::string_view::npos) { return std::nullopt; }
    const auto index = parse_index(pointer.substr(0, slash));
    if (!index || *index >= node_count) { return std::nullopt; }
    return std::pair(*index, pointer.substr(slash + 1));
}

}  // namespace

std::optional<Value> Scene::get(std::string_view pointer) const {
    constexpr std::string_view active = "/extensions/KHR_interactivity/activeCamera/";
    if (pointer.starts_with(active)) {
        // these always resolve; what the camera in use does not have reads as NaN
        const std::string_view name = pointer.substr(active.size());
        const double nan = std::numeric_limits<double>::quiet_NaN();
        if (name == "position") { return camera_ ? vector_value(camera_->position) : numbers_value(TypeKind::Float3, {nan, nan, nan}); }
        if (name == "rotation") { return camera_ ? vector_value(camera_->rotation) : numbers_value(TypeKind::Float4, {nan, nan, nan, nan}); }
        const bool perspective = name.starts_with("perspective/"), orthographic = name.starts_with("orthographic/");
        if (!perspective && !orthographic) { return std::nullopt; }
        const std::string_view field = name.substr(name.find('/') + 1);
        const bool applies = camera_ && camera_->orthographic == orthographic;
        if (field == (perspective ? "aspectRatio" : "xmag")) { return Value::of_float(applies ? camera_->first : nan); }
        if (field == (perspective ? "yfov" : "ymag")) { return Value::of_float(applies ? camera_->second : nan); }
        if (field == "znear") { return Value::of_float(applies ? camera_->znear : nan); }
        if (field == "zfar") { return Value::of_float(applies ? camera_->zfar : nan); }
        return std::nullopt;
    }

    if (const auto property = node_property(pointer, data_.nodes.size())) {
        const SceneNode& node = data_.nodes[property->first];
        const std::string_view name = property->second;
        if (name == "translation") { return vector_value(node.transform.translation); }
        if (name == "rotation") { return vector_value(node.transform.rotation); }
        if (name == "scale") { return vector_value(node.transform.scale); }
        if (name == "matrix") { return matrix_value(compose(node.transform)); }
        if (name == "globalMatrix") { return matrix_value(global_matrix(node)); }
        if (name == "mesh") { return node.mesh ? std::optional<Value>(ref_value("meshes", node.mesh)) : std::nullopt; }
        if (name == "camera") { return node.camera ? std::optional<Value>(ref_value("cameras", node.camera)) : std::nullopt; }
        if (name == "skin") { return node.skin ? std::optional<Value>(ref_value("skins", node.skin)) : std::nullopt; }
        if (name == "parent") { return node.parent ? std::optional<Value>(ref_value("nodes", node.parent)) : std::nullopt; }
        if (name == "children.length") { return Value::of_int(static_cast<std::int32_t>(node.children.size())); }
        // a node without a mesh has no weights at all, not an empty list
        if (name == "weights.length") { return node.mesh ? std::optional<Value>(Value::of_int(static_cast<std::int32_t>(node.weights.size()))) : std::nullopt; }
        constexpr std::string_view children = "children/", weights = "weights/";
        if (name.starts_with(children)) {
            const auto child = parse_index(name.substr(children.size()));
            return child && *child < node.children.size() ? std::optional<Value>(ref_value("nodes", node.children[*child])) : std::nullopt;
        }
        if (name.starts_with(weights)) {
            const auto weight = parse_index(name.substr(weights.size()));
            return weight && *weight < node.weights.size() ? std::optional<Value>(Value::of_float(node.weights[*weight])) : std::nullopt;
        }
    }

    const auto found = data_.properties.find(pointer);
    return found != data_.properties.end() ? std::optional<Value>(found->second.value) : std::nullopt;
}

bool Scene::set(std::string_view pointer, const Value& value) {
    if (const auto property = node_property(pointer, data_.nodes.size())) {
        SceneNode& node = data_.nodes[property->first];
        NodeTransform& transform = node.transform;
        const std::string_view name = property->second;
        if (name == "rotation") {
            if (value.kind != TypeKind::Float4) { return false; }
            for (std::size_t i = 0; i < 4; ++i) { transform.rotation[i] = value.n[i]; }
            return true;
        }
        if (name == "translation" || name == "scale") {
            if (value.kind != TypeKind::Float3) { return false; }
            auto& target = name == "scale" ? transform.scale : transform.translation;
            for (std::size_t i = 0; i < 3; ++i) { target[i] = value.n[i]; }
            return true;
        }
        constexpr std::string_view weights = "weights/";
        if (name.starts_with(weights)) {
            const auto weight = parse_index(name.substr(weights.size()));
            if (!weight || *weight >= node.weights.size() || value.kind != TypeKind::Float) { return false; }
            node.weights[*weight] = value.n[0];
            return true;
        }
    }
    const auto found = data_.properties.find(pointer);
    if (found == data_.properties.end() || found->second.read_only || found->second.value.kind != value.kind) { return false; }
    found->second.value = value;
    return true;
}

}  // namespace nrgltf
