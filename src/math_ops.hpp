// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "value.hpp"

#include <span>
#include <string_view>
#include <vector>

namespace nrgltf {

/**
 * An operation whose outputs depend only on its inputs. It receives the inputs in the order of
 * the operation table and fills the outputs in that order as well.
 */
using PureFunction = void (*)(std::span<const Value> in, std::span<Value> out);

/** The implementation of a pure operation, or nullptr when `op` is not one. */
PureFunction find_pure_function(std::string_view op);

/** Wraps a number to a 32-bit integer the way the specification's int arithmetic does. */
std::int32_t wrap_int32(double value);

}  // namespace nrgltf
