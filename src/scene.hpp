// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "value.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <string>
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
    /** Morph target weights: the node's own, else its mesh's; empty when the mesh has no targets. */
    std::vector<double> weights;
};

/** A property that only the graph changes, such as a material's colour. */
struct Property {
    Value value;
    bool read_only = false;
};

struct SceneData {
    std::vector<SceneNode> nodes;
    /** Every property outside node transforms and weights, by its JSON pointer. */
    std::map<std::string, Property, std::less<>> properties;
    /** The first node with a camera in the default scene, searched depth first. */
    std::optional<std::uint32_t> camera_node;
};

/**
 * Reads the part of glTF JSON that the glTF Object Model exposes: nodes, scenes, meshes,
 * materials (with the ratified material extensions and texture transforms), cameras, skins and
 * punctual lights, plus the asset capability and limit properties of KHR_interactivity.
 */
SceneData read_scene(std::string_view gltf_json);

/** The camera a host renders with, for the read-only activeCamera properties. */
struct ActiveCamera {
    std::array<double, 3> position{0, 0, 0};
    std::array<double, 4> rotation{0, 0, 0, 1};
    bool orthographic = false;
    /** Perspective: aspect ratio and vertical field of view. Orthographic: xmag and ymag. */
    double first = 1, second = 1;
    double znear = 0.1, zfar = 1000;
};

/**
 * The glTF Object Model of one loaded asset. Node transforms and morph target weights are kept
 * per node; matrices are derived from them; everything else is a table of properties filled
 * from the file. Pointers the model does not know do not resolve.
 */
class Scene final : public ObjectModel {
public:
    explicit Scene(SceneData data) : data_(std::move(data)) {}
    std::optional<Value> get(std::string_view pointer) const override;
    bool set(std::string_view pointer, const Value& value) override;
    const std::vector<SceneNode>& nodes() const { return data_.nodes; }
    const SceneData& data() const { return data_; }

    /** Without an active camera its properties still resolve, but read as NaN. */
    void set_active_camera(std::optional<ActiveCamera> camera) { camera_ = camera; }
    /** The active camera a camera node gives, for a view of the given aspect ratio. */
    std::optional<ActiveCamera> camera_of_node(std::uint32_t node, double aspect_ratio) const;

private:
    std::array<double, 16> global_matrix(const SceneNode& node) const;

    SceneData data_;
    std::optional<ActiveCamera> camera_;
};

}  // namespace nrgltf
