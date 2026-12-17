// SPDX-License-Identifier: Apache-2.0
#include "scene.hpp"

#include "math_ops.hpp"

#include <simdjson.h>

#include <charconv>
#include <format>
#include <span>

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

}  // namespace

std::vector<SceneNode> read_scene_nodes(std::string_view gltf_json) {
    std::vector<SceneNode> nodes;
    simdjson::dom::parser parser;
    simdjson::dom::element root;
    simdjson::dom::array array;
    if (parser.parse(simdjson::padded_string(gltf_json)).get(root) != simdjson::SUCCESS) { return nodes; }
    if (root["nodes"].get(array) != simdjson::SUCCESS) { return nodes; }
    static const PureFunction decompose = find_pure_function("math/matDecompose");
    for (const simdjson::dom::element element : array) {
        SceneNode node;
        NodeTransform& transform = node.transform;
        std::array<double, 16> matrix{};
        if (read_numbers(element, "matrix", matrix)) {
            Value in[1] = {matrix_value(matrix)};
            // outputs in table order: translation, rotation, scale
            Value out[3];
            decompose(std::span<const Value>(in), std::span<Value>(out));
            for (std::size_t i = 0; i < 3; ++i) { transform.translation[i] = out[0].n[i]; transform.scale[i] = out[2].n[i]; }
            for (std::size_t i = 0; i < 4; ++i) { transform.rotation[i] = out[1].n[i]; }
        } else {
            read_numbers(element, "translation", transform.translation);
            read_numbers(element, "rotation", transform.rotation);
            read_numbers(element, "scale", transform.scale);
        }
        node.mesh = read_index(element, "mesh");
        node.camera = read_index(element, "camera");
        node.skin = read_index(element, "skin");
        simdjson::dom::array children;
        if (element["children"].get(children) == simdjson::SUCCESS) {
            for (const simdjson::dom::element child : children) {
                std::uint64_t index = 0;
                if (child.get(index) == simdjson::SUCCESS && index < array.size()) { node.children.push_back(static_cast<std::uint32_t>(index)); }
            }
        }
        nodes.push_back(std::move(node));
    }
    for (std::uint32_t index = 0; index < nodes.size(); ++index) {
        for (const std::uint32_t child : nodes[index].children) {
            // a node has one parent; a second claim, or a node naming itself, is ignored
            if (child != index && !nodes[child].parent) { nodes[child].parent = index; }
        }
    }
    return nodes;
}

std::optional<Value> Scene::get(std::string_view pointer) const {
    if (pointer == "/nodes.length") { return Value::of_int(static_cast<std::int32_t>(nodes_.size())); }
    constexpr std::string_view prefix = "/nodes/";
    if (!pointer.starts_with(prefix)) { return std::nullopt; }
    pointer.remove_prefix(prefix.size());
    const std::size_t slash = pointer.find('/');
    if (slash == std::string_view::npos) { return std::nullopt; }
    const auto index = parse_index(pointer.substr(0, slash));
    if (!index || *index >= nodes_.size()) { return std::nullopt; }
    const SceneNode& node = nodes_[*index];
    const std::string_view name = pointer.substr(slash + 1);

    if (name == "translation") { return vector_value(node.transform.translation); }
    if (name == "rotation") { return vector_value(node.transform.rotation); }
    if (name == "scale") { return vector_value(node.transform.scale); }
    if (name == "matrix") { return matrix_value(compose(node.transform)); }
    if (name == "globalMatrix") {
        std::array<double, 16> matrix = compose(node.transform);
        // the step limit guards against a cycle in a malformed file
        std::size_t steps = 0;
        for (auto parent = node.parent; parent && steps < nodes_.size(); parent = nodes_[*parent].parent, ++steps) {
            matrix = multiply(compose(nodes_[*parent].transform), matrix);
        }
        return matrix_value(matrix);
    }
    if (name == "mesh") { return node.mesh ? std::optional<Value>(ref_value("meshes", node.mesh)) : std::nullopt; }
    if (name == "camera") { return node.camera ? std::optional<Value>(ref_value("cameras", node.camera)) : std::nullopt; }
    if (name == "skin") { return node.skin ? std::optional<Value>(ref_value("skins", node.skin)) : std::nullopt; }
    if (name == "children.length") { return Value::of_int(static_cast<std::int32_t>(node.children.size())); }
    constexpr std::string_view children = "children/";
    if (name.starts_with(children)) {
        const auto child = parse_index(name.substr(children.size()));
        if (child && *child < node.children.size()) { return ref_value("nodes", node.children[*child]); }
    }
    return std::nullopt;
}

bool Scene::set(std::string_view pointer, const Value& value) {
    constexpr std::string_view prefix = "/nodes/";
    if (!pointer.starts_with(prefix)) { return false; }
    pointer.remove_prefix(prefix.size());
    const std::size_t slash = pointer.find('/');
    if (slash == std::string_view::npos) { return false; }
    const auto index = parse_index(pointer.substr(0, slash));
    if (!index || *index >= nodes_.size()) { return false; }
    NodeTransform& transform = nodes_[*index].transform;
    const std::string_view name = pointer.substr(slash + 1);
    if (name == "rotation" && value.kind == TypeKind::Float4) {
        for (std::size_t i = 0; i < 4; ++i) { transform.rotation[i] = value.n[i]; }
        return true;
    }
    if (value.kind != TypeKind::Float3) { return false; }
    if (name == "translation") { for (std::size_t i = 0; i < 3; ++i) { transform.translation[i] = value.n[i]; } return true; }
    if (name == "scale") { for (std::size_t i = 0; i < 3; ++i) { transform.scale[i] = value.n[i]; } return true; }
    return false;
}

}  // namespace nrgltf
