// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "operations.hpp"

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nrgltf {

/** Thrown while reading interactivity data that the specification says must be rejected. */
struct InvalidInteractivity : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/**
 * A literal value of a graph. Numbers hold one entry per component (bool as 0 or 1); a ref holds
 * a JSON pointer, or nothing for a null reference. `has_value` is false when the JSON gave only a
 * type, in which case the type's default applies.
 */
struct Literal {
    std::uint32_t type = 0;
    bool has_value = false;
    std::vector<double> numbers;
    std::optional<std::string> pointer;
};

struct Variable {
    std::string name;
    Literal initial;
};

struct EventValue {
    std::string id;
    Literal initial;
};

struct Event {
    std::string id;
    std::string name;
    std::vector<EventValue> values;
};

struct DeclaredSocket {
    std::string id;
    std::uint32_t type = 0;
};

struct Declaration {
    std::string op;
    /** Empty for an operation of the core specification. */
    std::string extension;
    std::vector<DeclaredSocket> inputs;
    std::vector<DeclaredSocket> outputs;
    /** The operation's entry in the table, when it is a known core operation. */
    const Operation* operation = nullptr;
};

/** An input value socket wired to an output socket of an earlier node. */
struct Link {
    std::uint32_t node = 0;
    std::string socket;
};

struct NodeInput {
    std::string id;
    std::variant<Literal, Link> source;
    /** The type the socket carries, resolved during validation. */
    TypeKind kind = TypeKind::Custom;
};

struct NodeFlow {
    std::string id;
    std::uint32_t node = 0;
    std::string socket;
};

using ConfigurationItem = std::variant<std::monostate, bool, double, std::string>;

struct NodeConfiguration {
    std::string id;
    std::vector<ConfigurationItem> value;
};

struct NodeOutput {
    std::string id;
    TypeKind kind = TypeKind::Custom;
};

struct Node {
    std::uint32_t declaration = 0;
    std::vector<NodeConfiguration> configuration;
    std::vector<NodeInput> inputs;
    std::vector<NodeFlow> flows;
    /** The output value sockets and their resolved types. */
    std::vector<NodeOutput> outputs;
};

struct Graph {
    std::vector<TypeKind> types;
    std::vector<Variable> variables;
    std::vector<Event> events;
    std::vector<Declaration> declarations;
    std::vector<Node> nodes;
};

/**
 * Reads the default graph of the JSON text of a KHR_interactivity extension object and validates
 * it as the specification requires. Throws InvalidInteractivity when it must be rejected.
 */
Graph read_interactivity(std::string_view extension_json);

/**
 * Finds `extensions.KHR_interactivity` in glTF JSON and returns its JSON text, or nullopt when
 * the asset has none. Throws std::invalid_argument when the text is not a JSON object.
 */
std::optional<std::string> find_interactivity_extension(std::string_view gltf_json);

/** The JSON chunk of a .glb, or the data itself for a .gltf. Throws std::invalid_argument. */
std::string_view gltf_json_of(std::string_view data);

}  // namespace nrgltf
