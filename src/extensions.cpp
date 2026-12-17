// SPDX-License-Identifier: Apache-2.0
#include "extensions.hpp"

#include <simdjson.h>

#include <cstdint>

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

UiData read_ui(std::string_view gltf_json) {
    UiData ui;
    simdjson::dom::parser parser;
    simdjson::dom::element root, extension;
    if (parser.parse(simdjson::padded_string(gltf_json)).get(root) != simdjson::SUCCESS) { return ui; }
    if (root.at_pointer("/extensions/NRG_interactivity_ui").get(extension) != simdjson::SUCCESS || !extension.is_object()) { return ui; }
    simdjson::dom::array list;
    if (extension["locales"].get(list) == simdjson::SUCCESS) {
        for (const simdjson::dom::element locale : list) {
            std::string_view tag;
            ui.locales.emplace_back(locale.get(tag) == simdjson::SUCCESS ? tag : std::string_view());
        }
    }
    if (extension["strings"].get(list) == simdjson::SUCCESS) {
        for (const simdjson::dom::element entry : list) {
            // one text per locale; a missing one stays empty and is read from the first locale instead
            std::vector<std::string> texts(ui.locales.size());
            simdjson::dom::array given;
            if (entry["text"].get(given) == simdjson::SUCCESS) {
                std::size_t index = 0;
                for (const simdjson::dom::element text : given) {
                    std::string_view value;
                    if (index < texts.size() && text.get(value) == simdjson::SUCCESS) { texts[index] = value; }
                    ++index;
                }
            }
            ui.strings.push_back(std::move(texts));
        }
    }
    if (extension["speakers"].get(list) == simdjson::SUCCESS) {
        for (const simdjson::dom::element entry : list) {
            UiData::Speaker speaker;
            std::int64_t number = 0;
            if (entry["name"].get(number) == simdjson::SUCCESS && number >= 0 && number < static_cast<std::int64_t>(ui.strings.size())) {
                speaker.name = static_cast<int>(number);
            }
            if (entry["node"].get(number) == simdjson::SUCCESS && number >= 0 && number <= 0x7fffffff) { speaker.node = static_cast<int>(number); }
            ui.speakers.push_back(speaker);
        }
    }
    return ui;
}

}  // namespace nrgltf
