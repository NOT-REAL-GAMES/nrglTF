// SPDX-License-Identifier: Apache-2.0
//
// Reading and validating a KHR_interactivity graph. The rules follow the Validation section of
// the specification and its JSON schemas; each check names the rule it enforces in its message.
#include "graph.hpp"

#include "templates.hpp"

#include <simdjson.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <set>
#include <tuple>

namespace nrgltf {
namespace {

using simdjson::dom::array;
using simdjson::dom::element;
using simdjson::dom::object;

template <typename... Args>
[[noreturn]] void fail(std::format_string<Args...> format, Args&&... args) {
    throw InvalidInteractivity(std::format(format, std::forward<Args>(args)...));
}

constexpr std::string_view kSignatures[] = {
    "bool", "int", "float", "float2", "float3", "float4", "float2x2", "float3x3", "float4x4", "ref", "custom",
};
constexpr std::size_t kComponentCounts[] = {1, 1, 1, 2, 3, 4, 4, 9, 16, 1};

std::string_view signature_of(TypeKind kind) { return kSignatures[static_cast<std::size_t>(kind)]; }

bool is_float_kind(TypeKind kind) { return kind >= TypeKind::Float && kind <= TypeKind::Float4x4; }

// ---- JSON access ----------------------------------------------------------------------------

/** A JSON number with an integral value. JSON does not tell 1 from 1.0, and neither do we. */
std::optional<std::int64_t> as_integer(element value) {
    if (value.is_int64()) { return value.get_int64().value(); }
    if (value.is_uint64()) { return std::nullopt; }  // beyond int64, so beyond every index and int32
    if (value.is_double()) {
        const double number = value.get_double().value();
        if (std::isfinite(number) && number == std::floor(number) && std::fabs(number) < 9.0e15) {
            return static_cast<std::int64_t>(number);
        }
    }
    return std::nullopt;
}

std::optional<double> as_number(element value) {
    if (value.is_number()) { return value.get_double().value(); }
    return std::nullopt;
}

std::optional<element> member(object parent, std::string_view key) {
    element value;
    if (parent.at_key(key).get(value) == simdjson::SUCCESS) { return value; }
    return std::nullopt;
}

object require_object(element value, std::string_view what) {
    if (!value.is_object()) { fail("{} must be an object", what); }
    return value.get_object().value();
}

/** An optional array property that, when present, must have at least one item. */
std::vector<element> optional_array(object parent, std::string_view key, std::string_view what) {
    std::vector<element> items;
    const auto value = member(parent, key);
    if (!value) { return items; }
    if (!value->is_array()) { fail("{} must be an array", what); }
    const array list = value->get_array().value();
    for (const element item : list) { items.push_back(item); }
    if (items.empty()) { fail("{} must not be empty", what); }
    return items;
}

/** An optional object property that, when present, must have at least one property. */
std::optional<object> optional_map(object parent, std::string_view key, std::string_view what) {
    const auto value = member(parent, key);
    if (!value) { return std::nullopt; }
    const object map = require_object(*value, what);
    if (map.size() == 0) { fail("{} must not be empty", what); }
    return map;
}

std::string optional_string(object parent, std::string_view key, std::string_view what) {
    const auto value = member(parent, key);
    if (!value) { return {}; }
    if (!value->is_string()) { fail("{} must be a string", what); }
    return std::string(value->get_string().value());
}

/** A glTF id: a non-negative integer. */
std::uint32_t require_id(element value, std::string_view what) {
    const auto id = as_integer(value);
    if (!id || *id < 0) { fail("{} must be a non-negative integer", what); }
    if (*id > std::numeric_limits<std::int32_t>::max()) { fail("{} is out of range", what); }
    return static_cast<std::uint32_t>(*id);
}

// ---- the graph being read -------------------------------------------------------------------

struct Reader {
    Graph graph;

    TypeKind kind_of(std::uint32_t type, std::string_view what) const {
        if (type >= graph.types.size()) { fail("{} refers to type {}, which does not exist", what, type); }
        return graph.types[type];
    }

    /** Reads `{ "type": id, "value": [...] }`, checking the value against the type. */
    Literal read_literal(object source, std::string_view what) const {
        Literal literal;
        const auto type = member(source, "type");
        if (!type) { fail("{} has no type", what); }
        literal.type = require_id(*type, std::format("the type of {}", what));
        const TypeKind kind = kind_of(literal.type, what);

        const auto value = member(source, "value");
        if (!value) { return literal; }
        if (!value->is_array()) { fail("the value of {} must be an array", what); }
        const array items = value->get_array().value();
        if (items.size() == 0) { fail("the value of {} must not be empty", what); }
        // a custom type's value is defined by an extension we do not know
        if (kind == TypeKind::Custom) { return literal; }
        literal.has_value = true;
        if (items.size() != kComponentCounts[static_cast<std::size_t>(kind)]) {
            fail("the value of {} has {} components, but {} needs {}", what, items.size(), signature_of(kind),
                 kComponentCounts[static_cast<std::size_t>(kind)]);
        }
        for (const element item : items) {
            if (kind == TypeKind::Bool) {
                if (!item.is_bool()) { fail("the value of {} must be a boolean", what); }
                literal.numbers.push_back(item.get_bool().value() ? 1.0 : 0.0);
            } else if (kind == TypeKind::Int) {
                const auto integer = as_integer(item);
                if (!integer || *integer < std::numeric_limits<std::int32_t>::min() || *integer > std::numeric_limits<std::int32_t>::max()) {
                    fail("the value of {} must be a 32-bit integer", what);
                }
                literal.numbers.push_back(static_cast<double>(*integer));
            } else if (kind == TypeKind::Ref) {
                if (item.is_null()) { continue; }
                if (!item.is_string() || !is_json_pointer(item.get_string().value())) {
                    fail("the value of {} must be null or a JSON pointer", what);
                }
                literal.pointer = std::string(item.get_string().value());
            } else if (const auto number = as_number(item)) {
                literal.numbers.push_back(*number);
            } else if (item.is_string()) {
                // JSON has no spelling for the non-finite floats
                const std::string_view text = item.get_string().value();
                if (text == "NaN") { literal.numbers.push_back(std::numeric_limits<double>::quiet_NaN()); }
                else if (text == "Infinity") { literal.numbers.push_back(std::numeric_limits<double>::infinity()); }
                else if (text == "-Infinity") { literal.numbers.push_back(-std::numeric_limits<double>::infinity()); }
                else { fail("the value of {} has a component that is not a number", what); }
            } else {
                fail("the value of {} has a component that is not a number", what);
            }
        }
        return literal;
    }

    void read_types(object source) {
        std::set<TypeKind> seen;
        for (const element item : optional_array(source, "types", "types")) {
            const object type = require_object(item, "a type");
            const auto signature = member(type, "signature");
            if (!signature || !signature->is_string()) { fail("a type needs a signature string"); }
            const std::string_view text = signature->get_string().value();
            const auto found = std::ranges::find(kSignatures, text);
            if (found == std::end(kSignatures)) { fail("unknown type signature \"{}\"", text); }
            const auto kind = static_cast<TypeKind>(found - std::begin(kSignatures));
            if (kind != TypeKind::Custom && !seen.insert(kind).second) { fail("type signature \"{}\" is listed twice", text); }
            graph.types.push_back(kind);
        }
    }

    void read_variables(object source) {
        const auto items = optional_array(source, "variables", "variables");
        if (!items.empty() && !member(source, "types")) { fail("variables need the types array"); }
        for (std::size_t i = 0; i < items.size(); ++i) {
            const std::string what = std::format("variable {}", i);
            const object variable = require_object(items[i], what);
            graph.variables.push_back({optional_string(variable, "name", what + " name"), read_literal(variable, what)});
        }
    }

    void read_events(object source) {
        std::set<std::string> ids;
        const auto items = optional_array(source, "events", "events");
        for (std::size_t i = 0; i < items.size(); ++i) {
            const std::string what = std::format("event {}", i);
            const object source_event = require_object(items[i], what);
            Event event;
            event.name = optional_string(source_event, "name", what + " name");
            if (member(source_event, "id")) {
                event.id = optional_string(source_event, "id", what + " id");
                if (!ids.insert(event.id).second) { fail("event id \"{}\" is used twice", event.id); }
            }
            if (const auto values = optional_map(source_event, "values", what + " values")) {
                for (const auto [key, value] : *values) {
                    if (key == "event") { fail("{} uses the reserved value id \"event\"", what); }
                    const std::string value_what = std::format("{} value \"{}\"", what, key);
                    event.values.push_back({std::string(key), read_literal(require_object(value, value_what), value_what)});
                }
            }
            graph.events.push_back(std::move(event));
        }
    }

    std::vector<DeclaredSocket> read_declared_sockets(object declaration, std::string_view key, std::string_view what) const {
        std::vector<DeclaredSocket> sockets;
        if (const auto map = optional_map(declaration, key, std::format("{} {}", what, key))) {
            for (const auto [id, value] : *map) {
                const std::string socket_what = std::format("{} socket \"{}\"", what, id);
                const auto type = member(require_object(value, socket_what), "type");
                if (!type) { fail("{} has no type", socket_what); }
                const std::uint32_t type_id = require_id(*type, std::format("the type of {}", socket_what));
                kind_of(type_id, socket_what);
                sockets.push_back({std::string(id), type_id});
            }
        }
        return sockets;
    }

    void read_declarations(object source) {
        // two declarations are the same when op, extension and input sockets (ids and types) match
        std::set<std::tuple<std::string, std::string, std::vector<std::pair<std::string, std::uint32_t>>>> seen;
        const auto items = optional_array(source, "declarations", "declarations");
        for (std::size_t i = 0; i < items.size(); ++i) {
            const std::string what = std::format("declaration {}", i);
            const object source_declaration = require_object(items[i], what);
            Declaration declaration;
            const auto op = member(source_declaration, "op");
            if (!op || !op->is_string()) { fail("{} needs an op string", what); }
            declaration.op = std::string(op->get_string().value());
            declaration.extension = optional_string(source_declaration, "extension", what + " extension");
            const bool has_sockets = member(source_declaration, "inputValueSockets") || member(source_declaration, "outputValueSockets");
            if (has_sockets && !member(source_declaration, "extension")) { fail("{} declares sockets without naming an extension", what); }
            declaration.inputs = read_declared_sockets(source_declaration, "inputValueSockets", what);
            declaration.outputs = read_declared_sockets(source_declaration, "outputValueSockets", what);

            if (declaration.extension.empty()) {
                declaration.operation = find_operation(declaration.op);
                if (declaration.operation == nullptr || !declaration.operation->extension.empty()) {
                    fail("{} names the unknown core operation \"{}\"", what, declaration.op);
                }
                if (has_sockets) { fail("{} redefines the sockets of a core operation", what); }
            }

            std::vector<std::pair<std::string, std::uint32_t>> inputs;
            for (const DeclaredSocket& socket : declaration.inputs) { inputs.emplace_back(socket.id, socket.type); }
            std::ranges::sort(inputs);
            if (!seen.emplace(declaration.op, declaration.extension, std::move(inputs)).second) {
                fail("{} repeats an earlier declaration of \"{}\"", what, declaration.op);
            }
            graph.declarations.push_back(std::move(declaration));
        }
    }

    // ---- nodes ----

    static const NodeConfiguration* configuration(const Node& node, std::string_view id) {
        const auto found = std::ranges::find(node.configuration, id, &NodeConfiguration::id);
        return found == node.configuration.end() ? nullptr : &*found;
    }

    /** A configuration item that must be an index below `count`. */
    static std::uint32_t configured_index(const ConfigurationItem& item, std::size_t count, std::string_view what) {
        const double* number = std::get_if<double>(&item);
        if (number == nullptr || *number < 0 || *number != std::floor(*number) || *number >= static_cast<double>(count)) {
            fail("{} is not a valid index", what);
        }
        return static_cast<std::uint32_t>(*number);
    }

    void read_node_structure(object source, std::size_t index, Node& node) const {
        const std::string what = std::format("node {}", index);
        const auto declaration = member(source, "declaration");
        if (!declaration) { fail("{} has no declaration", what); }
        node.declaration = require_id(*declaration, what + " declaration");
        if (node.declaration >= graph.declarations.size()) { fail("{} refers to declaration {}, which does not exist", what, node.declaration); }

        if (const auto map = optional_map(source, "configuration", what + " configuration")) {
            for (const auto [key, value] : *map) {
                const std::string item_what = std::format("{} configuration \"{}\"", what, key);
                NodeConfiguration entry{std::string(key), {}};
                if (const auto items = member(require_object(value, item_what), "value")) {
                    if (!items->is_array()) { fail("the value of {} must be an array", item_what); }
                    const array list = items->get_array().value();
                    for (const element item : list) {
                        if (item.is_bool()) { entry.value.emplace_back(item.get_bool().value()); }
                        else if (item.is_number()) { entry.value.emplace_back(item.get_double().value()); }
                        else if (item.is_string()) { entry.value.emplace_back(std::string(item.get_string().value())); }
                        else { entry.value.emplace_back(std::monostate{}); }
                    }
                    if (entry.value.empty()) { fail("the value of {} must not be empty", item_what); }
                }
                node.configuration.push_back(std::move(entry));
            }
        }

        if (const auto map = optional_map(source, "values", what + " values")) {
            for (const auto [key, value] : *map) {
                const std::string input_what = std::format("{} input \"{}\"", what, key);
                const object input = require_object(value, input_what);
                const auto from = member(input, "node");
                const auto socket = member(input, "socket");
                const auto type = member(input, "type");
                const bool has_value = member(input, "value").has_value();
                if (from && has_value) { fail("{} has both a node and a value", input_what); }
                if (socket && !from) { fail("{} names a socket without a node", input_what); }
                if (has_value && !type) { fail("{} has a value without a type", input_what); }
                if (!from && !type) { fail("{} needs a node or a type", input_what); }
                if (socket && !socket->is_string()) { fail("the socket of {} must be a string", input_what); }
                NodeInput entry{std::string(key), {}, TypeKind::Custom};
                if (from) {
                    const std::uint32_t from_node = require_id(*from, std::format("the node of {}", input_what));
                    if (from_node >= index) { fail("{} must be wired to an earlier node", input_what); }
                    const std::string from_socket = socket ? std::string(socket->get_string().value()) : std::string("value");
                    const Node& producer = graph.nodes[from_node];
                    const auto output = std::ranges::find(producer.outputs, from_socket, &NodeOutput::id);
                    if (output == producer.outputs.end()) {
                        fail("{} is wired to output \"{}\" of node {}, which does not exist", input_what, from_socket, from_node);
                    }
                    if (type) {
                        const TypeKind declared = kind_of(require_id(*type, std::format("the type of {}", input_what)), input_what);
                        if (declared != output->kind) { fail("{} declares type {}, but is wired to a {} output", input_what, signature_of(declared), signature_of(output->kind)); }
                    }
                    entry.kind = output->kind;
                    entry.source = Link{from_node, from_socket};
                } else {
                    Literal literal = read_literal(input, input_what);
                    entry.kind = graph.types[literal.type];
                    entry.source = std::move(literal);
                }
                node.inputs.push_back(std::move(entry));
            }
        }

        if (const auto map = optional_map(source, "flows", what + " flows")) {
            for (const auto [key, value] : *map) {
                const std::string flow_what = std::format("{} flow \"{}\"", what, key);
                const object flow = require_object(value, flow_what);
                const auto target = member(flow, "node");
                if (!target) { fail("{} has no node", flow_what); }
                NodeFlow entry{std::string(key), require_id(*target, std::format("the node of {}", flow_what)), "in"};
                if (const auto socket = member(flow, "socket")) {
                    if (!socket->is_string()) { fail("the socket of {} must be a string", flow_what); }
                    entry.socket = std::string(socket->get_string().value());
                }
                node.flows.push_back(std::move(entry));
            }
        }
    }

    /** Checks a node against its operation and resolves the types of its output sockets. */
    void resolve_node(std::size_t index, std::size_t node_count, Node& node) const {
        const Declaration& declaration = graph.declarations[node.declaration];
        const std::string_view op = declaration.op;
        const Operation* spec = declaration.operation;

        for (const NodeFlow& flow : node.flows) {
            if (flow.node >= node_count) { fail("node {} flow \"{}\" leads to node {}, which does not exist", index, flow.id, flow.node); }
            if (flow.node <= index) { fail("node {} flow \"{}\" must lead to a later node", index, flow.id); }
        }

        const auto require_input = [&](std::string_view id, std::uint16_t allowed) -> TypeKind {
            const auto found = std::ranges::find(node.inputs, id, &NodeInput::id);
            if (found == node.inputs.end()) { fail("node {} ({}) has no input \"{}\"", index, op, id); }
            if ((type_bit(found->kind) & allowed) == 0) { fail("node {} ({}) input \"{}\" cannot be {}", index, op, id, signature_of(found->kind)); }
            return found->kind;
        };
        constexpr std::uint16_t any_type = 0x7ff;
        const auto set_output = [&](std::string_view id, TypeKind kind) {
            const auto found = std::ranges::find(node.outputs, id, &NodeOutput::id);
            if (found == node.outputs.end()) { node.outputs.push_back({std::string(id), kind}); } else { found->kind = kind; }
        };

        if (spec == nullptr) {
            // an extension operation has exactly the value sockets its declaration defines
            for (const DeclaredSocket& socket : declaration.inputs) { require_input(socket.id, type_bit(graph.types[socket.type])); }
            for (const DeclaredSocket& socket : declaration.outputs) { set_output(socket.id, graph.types[socket.type]); }
            return;
        }

        std::optional<TypeKind> group;
        for (const OperationSocket& socket : spec->inputs()) {
            const TypeKind kind = require_input(socket.id, socket.types);
            if (socket.grouped) {
                if (group && *group != kind) { fail("node {} ({}) mixes {} and {} inputs", index, op, signature_of(*group), signature_of(kind)); }
                group = kind;
            }
        }
        for (const OperationSocket& socket : spec->outputs()) {
            set_output(socket.id, socket.grouped && group ? *group : static_cast<TypeKind>(socket.first_type));
        }

        const auto config = [&](std::string_view id) -> const std::vector<ConfigurationItem>* {
            const NodeConfiguration* entry = configuration(node, id);
            return entry != nullptr && !entry->value.empty() ? &entry->value : nullptr;
        };

        if (op.starts_with("variable/")) {
            const auto* ids = config(op == "variable/set" ? "variables" : "variable");
            if (ids == nullptr) { fail("node {} ({}) does not say which variable it uses", index, op); }
            std::vector<std::uint32_t> variables;
            for (const ConfigurationItem& item : *ids) {
                variables.push_back(configured_index(item, graph.variables.size(), std::format("node {} ({}) variable", index, op)));
            }
            const TypeKind kind = graph.types[graph.variables[variables.front()].initial.type];
            if (op == "variable/get") { set_output("value", kind); }
            if (op == "variable/set") {
                for (const std::uint32_t variable : variables) {
                    require_input(std::to_string(variable), type_bit(graph.types[graph.variables[variable].initial.type]));
                }
            }
            if (op == "variable/interpolate") {
                require_input("value", type_bit(kind));
                if (!is_float_kind(kind)) { fail("node {} interpolates a {} variable; only float types can be interpolated", index, signature_of(kind)); }
                const auto* slerp = config("useSlerp");
                const bool* use_slerp = slerp != nullptr && slerp->size() == 1 ? std::get_if<bool>(&slerp->front()) : nullptr;
                if (use_slerp == nullptr || (*use_slerp && kind != TypeKind::Float4)) { fail("node {} ({}) has an invalid useSlerp configuration", index, op); }
            }
        }

        if (op == "event/send" || op == "event/receive") {
            const auto* id = config("event");
            if (id == nullptr) { fail("node {} ({}) does not say which event it uses", index, op); }
            const Event& event = graph.events[configured_index(id->front(), graph.events.size(), std::format("node {} ({}) event", index, op))];
            for (const EventValue& value : event.values) {
                const TypeKind kind = graph.types[value.initial.type];
                if (op == "event/send") { require_input(value.id, type_bit(kind)); } else { set_output(value.id, kind); }
            }
        }

        if (op.starts_with("pointer/")) {
            const auto* pointer = config("pointer");
            const std::string* text = pointer != nullptr && pointer->size() == 1 ? std::get_if<std::string>(&pointer->front()) : nullptr;
            if (text == nullptr) { fail("node {} ({}) needs one pointer string", index, op); }
            const auto parameters = parse_pointer_template(*text);
            if (!parameters) { fail("node {} ({}) has the invalid pointer template \"{}\"", index, op, *text); }
            const auto* type = config("type");
            if (type == nullptr) { fail("node {} ({}) does not say which type it accesses", index, op); }
            const TypeKind kind = graph.types[configured_index(type->front(), graph.types.size(), std::format("node {} ({}) type", index, op))];
            for (const PointerParameter& parameter : *parameters) {
                const bool reserved = (op == "pointer/set" && parameter.id == "value")
                    || (op == "pointer/interpolate" && (parameter.id == "value" || parameter.id == "duration" || parameter.id == "p1" || parameter.id == "p2"));
                if (reserved) { fail("node {} ({}) uses the reserved id \"{}\" as a pointer parameter", index, op, parameter.id); }
                require_input(parameter.id, type_bit(parameter.is_index ? TypeKind::Int : TypeKind::Ref));
            }
            if (op == "pointer/get") { set_output("value", kind); } else { require_input("value", type_bit(kind)); }
            if (op == "pointer/interpolate" && !is_float_kind(kind)) { fail("node {} interpolates a {} property; only float types can be interpolated", index, signature_of(kind)); }
        }

        if (op == "math/switch") {
            const TypeKind kind = require_input("default", any_type);
            if (const auto* cases = config("cases")) {
                // a cases list with anything but 32-bit integers falls back to the default configuration
                std::set<std::int32_t> values;
                bool valid = true;
                for (const ConfigurationItem& item : *cases) {
                    const double* number = std::get_if<double>(&item);
                    if (number == nullptr || *number != std::floor(*number) || *number < std::numeric_limits<std::int32_t>::min()
                        || *number > std::numeric_limits<std::int32_t>::max()) {
                        valid = false;
                        break;
                    }
                    values.insert(static_cast<std::int32_t>(*number));
                }
                if (valid) {
                    for (const std::int32_t value : values) { require_input(std::to_string(value), type_bit(kind)); }
                }
            }
            set_output("value", kind);
        }

        if (op == "debug/log") {
            if (const auto* message = config("message")) {
                if (const std::string* text = std::get_if<std::string>(&message->front())) {
                    if (const auto parameters = parse_message_template(*text)) {
                        for (const std::string& id : *parameters) { require_input(id, any_type); }
                    }
                }
            }
        }
    }

    void read_nodes(object source) {
        const auto items = optional_array(source, "nodes", "nodes");
        if (!items.empty() && !member(source, "declarations")) { fail("nodes need the declarations array"); }
        graph.nodes.reserve(items.size());
        for (std::size_t i = 0; i < items.size(); ++i) {
            Node node;
            read_node_structure(require_object(items[i], std::format("node {}", i)), i, node);
            resolve_node(i, items.size(), node);
            graph.nodes.push_back(std::move(node));
        }
    }
};

}  // namespace

Graph read_interactivity(std::string_view extension_json) {
    simdjson::dom::parser parser;
    element root;
    if (parser.parse(simdjson::padded_string(extension_json)).get(root) != simdjson::SUCCESS) { fail("the extension is not valid JSON"); }
    const object extension = require_object(root, "the extension");
    const auto graphs = member(extension, "graphs");
    if (!graphs || !graphs->is_array() || graphs->get_array().value().size() == 0) { fail("graphs must be a non-empty array"); }
    const array list = graphs->get_array().value();
    std::uint32_t index = 0;
    if (const auto chosen = member(extension, "graph")) {
        index = require_id(*chosen, "the default graph index");
        if (index >= list.size()) { fail("the default graph index {} is out of range", index); }
    }
    // only the default graph runs, so only it has to be valid
    const object source = require_object(list.at(index).value(), "the default graph");
    if (const auto name = member(source, "name"); name && !name->is_string()) { fail("the graph name must be a string"); }

    Reader reader;
    reader.read_types(source);
    reader.read_variables(source);
    reader.read_events(source);
    reader.read_declarations(source);
    reader.read_nodes(source);
    return std::move(reader.graph);
}

}  // namespace nrgltf
