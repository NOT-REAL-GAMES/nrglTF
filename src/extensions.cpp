// SPDX-License-Identifier: Apache-2.0
#include "extensions.hpp"

#include <simdjson.h>

#include <cmath>
#include <cstdint>
#include <iterator>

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

LinkData read_links(std::string_view gltf_json) {
    LinkData links;
    simdjson::dom::parser parser;
    simdjson::dom::element root, extension;
    if (parser.parse(simdjson::padded_string(gltf_json)).get(root) != simdjson::SUCCESS) { return links; }
    if (root.at_pointer("/extensions/NRG_interactivity_scene").get(extension) != simdjson::SUCCESS || !extension.is_object()) { return links; }
    simdjson::dom::array list;
    if (extension["assets"].get(list) == simdjson::SUCCESS) {
        for (const simdjson::dom::element entry : list) {
            LinkData::Asset asset;
            std::string_view text;
            if (entry["uri"].get(text) == simdjson::SUCCESS) { asset.uri = text; }
            if (entry["name"].get(text) == simdjson::SUCCESS) { asset.name = text; }
            // relative only: no scheme, no authority, not rooted
            const std::string_view first = std::string_view(asset.uri).substr(0, asset.uri.find('/'));
            asset.usable = !asset.uri.empty() && asset.uri.front() != '/' && asset.uri.front() != '\\' && first.find(':') == std::string_view::npos;
            links.assets.push_back(std::move(asset));
        }
    }
    if (extension["shared"].get(list) == simdjson::SUCCESS) {
        for (const simdjson::dom::element entry : list) {
            LinkData::Shared shared;
            std::string_view text;
            if (entry["name"].get(text) == simdjson::SUCCESS) { shared.name = text; }
            if (entry["signature"].get(text) == simdjson::SUCCESS) {
                // every signature but ref, in the order of TypeKind
                static constexpr std::string_view kSignatures[] = {"bool", "int", "float", "float2", "float3", "float4", "float2x2", "float3x3", "float4x4"};
                for (std::size_t kind = 0; kind < std::size(kSignatures); ++kind) {
                    if (kSignatures[kind] == text) { shared.kind = static_cast<TypeKind>(kind); }
                }
            }
            if (shared.name.empty()) { shared.kind = TypeKind::Custom; }
            if (shared.kind != TypeKind::Custom) {
                shared.initial = Value::default_of(shared.kind);
                // an initial value with the wrong number of components, or a non-number in it, is not applied
                simdjson::dom::array given;
                if (entry["value"].get(given) == simdjson::SUCCESS && given.size() == component_count(shared.kind)) {
                    Value value = shared.initial;
                    bool usable = true;
                    std::size_t index = 0;
                    for (const simdjson::dom::element item : given) {
                        double number = 0;
                        bool flag = false;
                        if (shared.kind == TypeKind::Bool) {
                            if (item.get(flag) == simdjson::SUCCESS) { value.n[index] = flag ? 1.0 : 0.0; } else { usable = false; }
                        } else if (item.get(number) == simdjson::SUCCESS) {
                            value.n[index] = number;
                            if (shared.kind == TypeKind::Int && !(number >= -2147483648.0 && number <= 2147483647.0 && number == std::trunc(number))) { usable = false; }
                        } else {
                            usable = false;
                        }
                        ++index;
                    }
                    if (usable) { shared.initial = std::move(value); }
                }
            }
            links.shared.push_back(std::move(shared));
        }
    }
    return links;
}

}  // namespace nrgltf
