// SPDX-License-Identifier: Apache-2.0
#include "graph.hpp"

#include "animation.hpp"

#include <simdjson.h>

#include <cstring>

namespace nrgltf {
namespace {

std::uint32_t read_u32(std::string_view data, std::size_t offset) {
    // little-endian, whatever the host's byte order
    const auto byte = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + i])); };
    return byte(0) | (byte(1) << 8) | (byte(2) << 16) | (byte(3) << 24);
}

constexpr std::uint32_t kGlbMagic = 0x46546C67;   // "glTF"
constexpr std::uint32_t kJsonChunk = 0x4E4F534A;  // "JSON"

}  // namespace

std::string_view gltf_json_of(std::string_view data) {
    if (data.size() >= 4 && read_u32(data, 0) == kGlbMagic) {
        if (data.size() < 20) { throw std::invalid_argument("truncated .glb header"); }
        if (read_u32(data, 4) != 2) { throw std::invalid_argument("unsupported .glb version"); }
        const std::uint32_t chunk_length = read_u32(data, 12);
        if (read_u32(data, 16) != kJsonChunk) { throw std::invalid_argument("the first .glb chunk is not JSON"); }
        if (chunk_length > data.size() - 20) { throw std::invalid_argument("truncated .glb JSON chunk"); }
        return data.substr(20, chunk_length);
    }
    // a UTF-8 byte order mark is not allowed by glTF, but is harmless to skip
    if (data.starts_with("\xEF\xBB\xBF")) { data.remove_prefix(3); }
    return data;
}

std::string_view glb_binary_of(std::string_view data) {
    constexpr std::uint32_t kBinChunk = 0x004E4942;  // "BIN"
    if (data.size() < 20 || read_u32(data, 0) != kGlbMagic) { return {}; }
    // chunks follow the 12-byte header, each with an 8-byte header of its own and padded to 4 bytes
    std::size_t offset = 12;
    while (data.size() - offset >= 8) {
        const std::uint32_t length = read_u32(data, offset);
        const std::uint32_t type = read_u32(data, offset + 4);
        if (length > data.size() - offset - 8) { return {}; }
        if (type == kBinChunk) { return data.substr(offset + 8, length); }
        const std::size_t advance = 8 + static_cast<std::size_t>(length) + ((4 - length % 4) % 4);
        if (advance > data.size() - offset) { return {}; }
        offset += advance;
    }
    return {};
}

std::optional<std::string> find_interactivity_extension(std::string_view gltf_json) {
    simdjson::dom::parser parser;
    simdjson::dom::element root;
    if (parser.parse(simdjson::padded_string(gltf_json)).get(root) != simdjson::SUCCESS || !root.is_object()) {
        throw std::invalid_argument("not a JSON object");
    }
    simdjson::dom::element extension;
    if (root.at_pointer("/extensions/KHR_interactivity").get(extension) != simdjson::SUCCESS) { return std::nullopt; }
    return simdjson::minify(extension);
}

}  // namespace nrgltf
