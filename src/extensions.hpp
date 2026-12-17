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

/** The text of an asset and who says it (NRG_interactivity_ui). */
struct UiData {
    struct Speaker {
        /** String index of the name, or -1. */
        int name = -1;
        /** The glTF node the speaker is, or -1. */
        int node = -1;
    };
    /** BCP 47 language tags. */
    std::vector<std::string> locales;
    /** One entry per string, holding its text in each locale, in the order of `locales`. */
    std::vector<std::vector<std::string>> strings;
    std::vector<Speaker> speakers;
};

/** The contents of `extensions.NRG_interactivity_ui`; empty when the asset has none. */
UiData read_ui(std::string_view gltf_json);

}  // namespace nrgltf
