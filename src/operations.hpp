// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace nrgltf {

/** The value types of KHR_interactivity, in the order the operation table's type masks use. */
enum class TypeKind : std::uint8_t {
    Bool, Int, Float, Float2, Float3, Float4, Float2x2, Float3x3, Float4x4, Ref, Custom,
};

constexpr std::uint16_t type_bit(TypeKind kind) { return static_cast<std::uint16_t>(1u << static_cast<unsigned>(kind)); }

struct OperationSocket {
    std::string_view id;
    /** Bit set of the TypeKind values the socket accepts. */
    std::uint16_t types;
    /** The first accepted type, which an output has when nothing narrows it. */
    std::uint8_t first_type;
    /** Sockets in the type group share one type per node. */
    bool grouped;
};

struct Operation {
    std::string_view name;
    /** Empty for an operation of the core specification. */
    std::string_view extension;
    std::uint16_t input_begin, input_count, output_begin, output_count;

    std::span<const OperationSocket> inputs() const;
    std::span<const OperationSocket> outputs() const;
};

std::span<const Operation> operations();
const Operation* find_operation(std::string_view name);

}  // namespace nrgltf
