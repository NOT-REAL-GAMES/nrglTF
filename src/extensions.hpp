// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace nrgltf {

/** An abstract control declared by NRG_interactivity_input. The host binds it to a real one. */
struct InputAction {
    enum class Kind { Button, Axis1d, Axis2d };
    std::string name;
    Kind kind = Kind::Button;
    /** A conventional control the author has in mind, such as "confirm"; empty when none is given. */
    std::string hint;
};

/** The actions of `extensions.NRG_interactivity_input`, one per entry so that indices match the file. */
std::vector<InputAction> read_input_actions(std::string_view gltf_json);

}  // namespace nrgltf
