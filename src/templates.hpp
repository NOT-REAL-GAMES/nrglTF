// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nrgltf {

/** A parameter segment of a JSON pointer template: `[id]` takes an int, `{id}` takes a ref. */
struct PointerParameter {
    std::string id;
    bool is_index;
};

/** True for "" or a string of "/"-led tokens in which "~" is only used as "~0" or "~1". */
bool is_json_pointer(std::string_view text);

/** The parameters of a pointer template (Object Model Access), or nullopt when it is invalid. */
std::optional<std::vector<PointerParameter>> parse_pointer_template(std::string_view text);

/** The parameter ids of a debug/log message template, or nullopt when it is invalid. */
std::optional<std::vector<std::string>> parse_message_template(std::string_view text);

}  // namespace nrgltf
