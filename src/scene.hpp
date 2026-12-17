// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "value.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace nrgltf {

/**
 * What pointer/get, pointer/set and pointer/interpolate read and write. A pointer arrives with
 * its template parameters already filled in, such as "/nodes/3/translation".
 */
class ObjectModel {
public:
    virtual ~ObjectModel() = default;
    /** The property's value, or nullopt when the pointer does not resolve. */
    virtual std::optional<Value> get(std::string_view pointer) const = 0;
    /** False when the pointer does not resolve, the type differs or the property is read-only. */
    virtual bool set(std::string_view pointer, const Value& value) = 0;
};

struct NodeTransform {
    std::array<double, 3> translation{0, 0, 0};
    std::array<double, 4> rotation{0, 0, 0, 1};
    std::array<double, 3> scale{1, 1, 1};
};

struct SceneNode {
    NodeTransform transform;
    std::optional<std::uint32_t> parent, mesh, camera, skin;
    std::vector<std::uint32_t> children;
};

/** The nodes of glTF JSON with their local transforms; a `matrix` is decomposed. */
std::vector<SceneNode> read_scene_nodes(std::string_view gltf_json);

/**
 * The part of the glTF Object Model this version covers, all of it about nodes: translation,
 * rotation and scale can be read and written; matrix, globalMatrix, mesh, camera, skin, children
 * and the lengths of the node and children arrays can be read. Every other pointer does not
 * resolve.
 */
class Scene final : public ObjectModel {
public:
    explicit Scene(std::vector<SceneNode> nodes) : nodes_(std::move(nodes)) {}
    std::optional<Value> get(std::string_view pointer) const override;
    bool set(std::string_view pointer, const Value& value) override;
    const std::vector<SceneNode>& nodes() const { return nodes_; }

private:
    std::vector<SceneNode> nodes_;
};

}  // namespace nrgltf
