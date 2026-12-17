// SPDX-License-Identifier: Apache-2.0
#include "operations.hpp"

#include <algorithm>

namespace nrgltf {
namespace {
#include "operations.inc"
}  // namespace

std::span<const OperationSocket> Operation::inputs() const { return {kOperationSockets + input_begin, input_count}; }
std::span<const OperationSocket> Operation::outputs() const { return {kOperationSockets + output_begin, output_count}; }

std::span<const Operation> operations() { return kOperations; }

const Operation* find_operation(std::string_view name) {
    const auto it = std::ranges::lower_bound(kOperations, name, {}, &Operation::name);
    return it != std::end(kOperations) && it->name == name ? &*it : nullptr;
}

}  // namespace nrgltf
