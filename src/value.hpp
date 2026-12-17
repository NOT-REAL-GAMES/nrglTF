// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "graph.hpp"

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>

namespace nrgltf {

/** The number of components of a type; 0 for ref and custom. */
constexpr std::size_t component_count(TypeKind kind) {
    constexpr std::size_t counts[] = {1, 1, 1, 2, 3, 4, 4, 9, 16, 0, 0};
    return counts[static_cast<std::size_t>(kind)];
}

/**
 * A value on a socket or in a variable. Numbers hold bool (0 or 1), int (a whole number within
 * 32 bits) or float components; matrices are column-major, as in the glTF JSON. A ref holds a
 * JSON pointer, or nothing when it is null.
 */
struct Value {
    TypeKind kind = TypeKind::Float;
    std::array<double, 16> n{};
    std::optional<std::string> pointer;

    static Value of_bool(bool value) { Value v; v.kind = TypeKind::Bool; v.n[0] = value ? 1.0 : 0.0; return v; }
    static Value of_int(std::int32_t value) { Value v; v.kind = TypeKind::Int; v.n[0] = value; return v; }
    static Value of_float(double value) { Value v; v.kind = TypeKind::Float; v.n[0] = value; return v; }
    static Value of_ref(std::optional<std::string> pointer) { Value v; v.kind = TypeKind::Ref; v.pointer = std::move(pointer); return v; }

    /** The value a socket or variable of this type has when none is given. */
    static Value default_of(TypeKind kind) {
        Value v;
        v.kind = kind;
        if (kind >= TypeKind::Float && kind <= TypeKind::Float4x4) { v.n.fill(std::numeric_limits<double>::quiet_NaN()); }
        return v;
    }

    static Value from_literal(const Literal& literal, TypeKind kind) {
        Value v = default_of(kind);
        if (!literal.has_value) { return v; }
        // an empty pointer is how a null reference is written
        if (kind == TypeKind::Ref) { if (literal.pointer && !literal.pointer->empty()) { v.pointer = literal.pointer; } return v; }
        for (std::size_t i = 0; i < literal.numbers.size() && i < v.n.size(); ++i) { v.n[i] = literal.numbers[i]; }
        return v;
    }

    bool as_bool() const { return n[0] != 0.0; }
    std::int32_t as_int() const { return static_cast<std::int32_t>(n[0]); }
    double as_float() const { return n[0]; }
};

}  // namespace nrgltf
