// SPDX-License-Identifier: Apache-2.0
#include "extensions.hpp"

#include <simdjson.h>

namespace nrgltf {

std::vector<InputAction> read_input_actions(std::string_view gltf_json) {
    std::vector<InputAction> actions;
    simdjson::dom::parser parser;
    simdjson::dom::element root;
    simdjson::dom::array list;
    if (parser.parse(simdjson::padded_string(gltf_json)).get(root) != simdjson::SUCCESS) { return actions; }
    if (root.at_pointer("/extensions/NRG_interactivity_input/actions").get(list) != simdjson::SUCCESS) { return actions; }
    for (const simdjson::dom::element entry : list) {
        InputAction action;
        std::string_view text;
        if (entry["name"].get(text) == simdjson::SUCCESS) { action.name = text; }
        if (entry["hint"].get(text) == simdjson::SUCCESS) { action.hint = text; }
        // an entry with a kind this version does not know is kept as a button, so that later indices still match
        if (entry["kind"].get(text) == simdjson::SUCCESS) {
            action.kind = text == "axis1d" ? InputAction::Kind::Axis1d : text == "axis2d" ? InputAction::Kind::Axis2d : InputAction::Kind::Button;
        }
        actions.push_back(std::move(action));
    }
    return actions;
}

}  // namespace nrgltf
