// SPDX-License-Identifier: Apache-2.0
#include "templates.hpp"

#include <algorithm>

namespace nrgltf {
namespace {

// true when some maximal run of `delimiter` has odd length, that is, when one is not doubled
bool has_odd_run(std::string_view segment, char delimiter) {
    std::size_t run = 0;
    for (const char c : segment) {
        if (c == delimiter) {
            ++run;
        } else {
            if (run % 2 == 1) { return true; }
            run = 0;
        }
    }
    return run % 2 == 1;
}

std::string decode_token(std::string_view token) {
    std::string out;
    out.reserve(token.size());
    for (std::size_t i = 0; i < token.size(); ++i) {
        if (token[i] == '~' && i + 1 < token.size() && (token[i + 1] == '0' || token[i + 1] == '1')) {
            out.push_back(token[i + 1] == '1' ? '/' : '~');
            ++i;
        } else {
            out.push_back(token[i]);
        }
    }
    return out;
}

}  // namespace

bool is_json_pointer(std::string_view text) {
    if (!text.empty() && text.front() != '/') { return false; }
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '~') { continue; }
        if (i + 1 >= text.size() || (text[i + 1] != '0' && text[i + 1] != '1')) { return false; }
        ++i;
    }
    return true;
}

std::optional<std::vector<PointerParameter>> parse_pointer_template(std::string_view text) {
    if (!is_json_pointer(text)) { return std::nullopt; }
    std::vector<PointerParameter> parameters;
    std::size_t begin = 0;
    while (true) {
        const std::size_t end = text.find('/', begin);
        const std::string_view segment = text.substr(begin, end == std::string_view::npos ? end : end - begin);
        if (segment == "[" || segment == "{") { return std::nullopt; }
        // a segment is a parameter when it starts with a single bracket; doubled brackets are literal
        const bool is_index = segment.size() >= 1 && segment[0] == '[' && (segment.size() < 2 || segment[1] != '[');
        const bool is_ref = segment.size() >= 1 && segment[0] == '{' && (segment.size() < 2 || segment[1] != '{');
        if (!is_index && !is_ref) {
            for (const char delimiter : {'[', ']', '{', '}'}) {
                if (has_odd_run(segment, delimiter)) { return std::nullopt; }
            }
        } else {
            if (segment.back() != (is_index ? ']' : '}')) { return std::nullopt; }
            const std::string_view encoded = segment.substr(1, segment.size() - 2);
            if (encoded.empty() || encoded.find_first_of("[]{}") != std::string_view::npos) { return std::nullopt; }
            std::string id = decode_token(encoded);
            if (std::ranges::any_of(parameters, [&](const PointerParameter& p) { return p.id == id; })) { return std::nullopt; }
            parameters.push_back({std::move(id), is_index});
        }
        if (end == std::string_view::npos) { break; }
        begin = end + 1;
    }
    return parameters;
}

std::optional<std::vector<std::string>> parse_message_template(std::string_view text) {
    // the state machine of the specification (Debug Output Operations)
    std::vector<std::string> ids;
    int state = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '{') {
            if (state == 0) { state = 1; }
            else if (state == 1) { state = 0; }
            else { return std::nullopt; }
        } else if (c == '}') {
            if (state == 0) { state = 3; }
            else if (state == 3) { state = 0; }
            else if (state == 2) { ids.emplace_back(text.substr(start + 1, i - start - 1)); state = 0; }
            else { return std::nullopt; }
        } else if (state == 1) {
            start = i - 1;
            state = 2;
        } else if (state == 3) {
            return std::nullopt;
        }
    }
    if (state != 0) { return std::nullopt; }
    return ids;
}

}  // namespace nrgltf
