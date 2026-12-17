// SPDX-License-Identifier: Apache-2.0
#include "animation.hpp"

#include <simdjson.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>

namespace nrgltf {

namespace {

using simdjson::dom::array;
using simdjson::dom::element;

std::optional<std::string> decode_base64(std::string_view text) {
    std::string bytes;
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const char c : text) {
        int value;
        if (c >= 'A' && c <= 'Z') { value = c - 'A'; }
        else if (c >= 'a' && c <= 'z') { value = c - 'a' + 26; }
        else if (c >= '0' && c <= '9') { value = c - '0' + 52; }
        else if (c == '+' || c == '-') { value = 62; }
        else if (c == '/' || c == '_') { value = 63; }
        else if (c == '=') { break; }
        else { return std::nullopt; }
        buffer = (buffer << 6) | static_cast<std::uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes.push_back(static_cast<char>((buffer >> bits) & 0xff));
        }
    }
    return bytes;
}

std::optional<std::uint64_t> unsigned_of(element parent, std::string_view key) {
    std::uint64_t value = 0;
    if (parent[key].get(value) != simdjson::SUCCESS) { return std::nullopt; }
    return value;
}

/** Reads accessors on demand and keeps the buffers it had to decode or load. */
class Accessors {
public:
    Accessors(element root, std::string_view binary, const BufferLoader& load) : root_(root), binary_(binary), load_(load) {}

    /** The numbers of an accessor, `width` per element, or nullopt when it cannot be read. */
    std::optional<std::vector<double>> read(std::uint64_t index, std::size_t& width) {
        element accessor;
        if (root_["accessors"].at(index).get(accessor) != simdjson::SUCCESS) { return std::nullopt; }
        std::string_view type;
        const auto component = unsigned_of(accessor, "componentType");
        const auto count = unsigned_of(accessor, "count");
        const auto view_index = unsigned_of(accessor, "bufferView");
        if (!component || !count || !view_index || accessor["type"].get(type) != simdjson::SUCCESS) { return std::nullopt; }
        width = type == "SCALAR" ? 1 : type == "VEC2" ? 2 : type == "VEC3" ? 3 : type == "VEC4" ? 4 : 0;
        std::size_t size = 0;
        switch (*component) {
            case 5120: case 5121: size = 1; break;
            case 5122: case 5123: size = 2; break;
            case 5125: case 5126: size = 4; break;
            default: break;
        }
        if (width == 0 || size == 0) { return std::nullopt; }
        bool normalized = false;
        if (accessor["normalized"].get(normalized) != simdjson::SUCCESS) { normalized = false; }

        element view;
        if (root_["bufferViews"].at(*view_index).get(view) != simdjson::SUCCESS) { return std::nullopt; }
        const auto buffer_index = unsigned_of(view, "buffer");
        if (!buffer_index) { return std::nullopt; }
        const std::string_view* bytes = buffer(*buffer_index);
        if (bytes == nullptr) { return std::nullopt; }
        const std::uint64_t offset = unsigned_of(view, "byteOffset").value_or(0) + unsigned_of(accessor, "byteOffset").value_or(0);
        const std::uint64_t element_size = width * size;
        const std::uint64_t stride = std::max<std::uint64_t>(unsigned_of(view, "byteStride").value_or(0), element_size);
        // every element must lie inside the buffer; the checks are written so that they cannot overflow
        if (*count > 0) {
            if (offset > bytes->size() || element_size > bytes->size() - offset) { return std::nullopt; }
            if (*count - 1 > (bytes->size() - offset - element_size) / stride) { return std::nullopt; }
        }

        std::vector<double> numbers;
        numbers.reserve(static_cast<std::size_t>(*count) * width);
        for (std::uint64_t i = 0; i < *count; ++i) {
            const auto* at = reinterpret_cast<const unsigned char*>(bytes->data()) + offset + i * stride;
            for (std::size_t c = 0; c < width; ++c, at += size) {
                // little-endian, whatever the host's byte order
                std::uint32_t raw = 0;
                for (std::size_t b = 0; b < size; ++b) { raw |= static_cast<std::uint32_t>(at[b]) << (8 * b); }
                double value = 0;
                switch (*component) {
                    case 5120: value = static_cast<std::int8_t>(raw); if (normalized) { value = std::max(value / 127.0, -1.0); } break;
                    case 5121: value = raw; if (normalized) { value /= 255.0; } break;
                    case 5122: value = static_cast<std::int16_t>(raw); if (normalized) { value = std::max(value / 32767.0, -1.0); } break;
                    case 5123: value = raw; if (normalized) { value /= 65535.0; } break;
                    case 5125: value = raw; break;
                    default: { float f; std::memcpy(&f, &raw, sizeof f); value = f; break; }
                }
                numbers.push_back(value);
            }
        }
        return numbers;
    }

private:
    const std::string_view* buffer(std::uint64_t index) {
        if (const auto found = buffers_.find(index); found != buffers_.end()) { return found->second.second ? &found->second.first : nullptr; }
        auto& entry = buffers_[index];
        entry.second = false;
        element description;
        if (root_["buffers"].at(index).get(description) != simdjson::SUCCESS) { return nullptr; }
        std::string_view uri;
        if (description["uri"].get(uri) != simdjson::SUCCESS) {
            // only the first buffer may be the BIN chunk
            if (index != 0 || binary_.empty()) { return nullptr; }
            entry = {binary_, true};
        } else if (uri.starts_with("data:")) {
            const std::size_t comma = uri.find(',');
            if (comma == std::string_view::npos || !uri.substr(0, comma).ends_with(";base64")) { return nullptr; }
            auto decoded = decode_base64(uri.substr(comma + 1));
            if (!decoded) { return nullptr; }
            owned_.push_back(std::make_unique<std::string>(std::move(*decoded)));
            entry = {*owned_.back(), true};
        } else if (load_) {
            auto loaded = load_(uri);
            if (!loaded) { return nullptr; }
            owned_.push_back(std::make_unique<std::string>(std::move(*loaded)));
            entry = {*owned_.back(), true};
        } else {
            return nullptr;
        }
        return &entry.first;
    }

    element root_;
    std::string_view binary_;
    const BufferLoader& load_;
    std::map<std::uint64_t, std::pair<std::string_view, bool>> buffers_;
    std::vector<std::unique_ptr<std::string>> owned_;
};

void normalize_quaternion(double* q) {
    const double length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (length == 0 || !std::isfinite(length)) { q[0] = q[1] = q[2] = 0; q[3] = 1; return; }
    for (int i = 0; i < 4; ++i) { q[i] /= length; }
}

}  // namespace

void AnimationChannel::sample(double time, double* out) const {
    const bool spline = interpolation == Interpolation::CubicSpline;
    // where keyframe k's value starts in `output`
    const auto value_of = [&](std::size_t keyframe) { return output.data() + (spline ? keyframe * 3 + 1 : keyframe) * width; };
    const auto copy = [&](std::size_t keyframe) { std::copy_n(value_of(keyframe), width, out); };
    const std::size_t last = input.size() - 1;
    if (!(time > input.front())) { copy(0); return; }
    if (time >= input[last]) { copy(last); return; }
    const std::size_t next = static_cast<std::size_t>(std::upper_bound(input.begin(), input.end(), time) - input.begin());
    const std::size_t previous = next - 1;
    if (interpolation == Interpolation::Step) { copy(previous); return; }
    const double duration = input[next] - input[previous];
    const double t = (time - input[previous]) / duration;
    const double *a = value_of(previous), *b = value_of(next);
    if (spline) {
        const double* out_tangent = a + width;
        const double* in_tangent = b - width;
        const double t2 = t * t, t3 = t2 * t;
        const double h00 = 2 * t3 - 3 * t2 + 1, h10 = t3 - 2 * t2 + t, h01 = -2 * t3 + 3 * t2, h11 = t3 - t2;
        for (std::size_t i = 0; i < width; ++i) { out[i] = h00 * a[i] + h10 * duration * out_tangent[i] + h01 * b[i] + h11 * duration * in_tangent[i]; }
        if (path == Path::Rotation) { normalize_quaternion(out); }
        return;
    }
    if (path != Path::Rotation) {
        for (std::size_t i = 0; i < width; ++i) { out[i] = a[i] + (b[i] - a[i]) * t; }
        return;
    }
    // spherical interpolation along the shorter arc
    double to[4] = {b[0], b[1], b[2], b[3]};
    double cosine = a[0] * to[0] + a[1] * to[1] + a[2] * to[2] + a[3] * to[3];
    if (cosine < 0) {
        cosine = -cosine;
        for (double& component : to) { component = -component; }
    }
    double scale_a = 1 - t, scale_b = t;
    if (cosine <= 0.9995) {
        const double theta = std::acos(std::min(1.0, cosine));
        const double sine = std::sin(theta);
        scale_a = std::sin((1 - t) * theta) / sine;
        scale_b = std::sin(t * theta) / sine;
    }
    for (int i = 0; i < 4; ++i) { out[i] = a[i] * scale_a + to[i] * scale_b; }
    normalize_quaternion(out);
}

std::vector<Animation> read_animations(std::string_view gltf_json, std::string_view binary, const BufferLoader& load) {
    std::vector<Animation> animations;
    simdjson::dom::parser parser;
    element root;
    array list;
    if (parser.parse(simdjson::padded_string(gltf_json)).get(root) != simdjson::SUCCESS) { return animations; }
    if (root["animations"].get(list) != simdjson::SUCCESS) { return animations; }
    Accessors accessors(root, binary, load);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (const element description : list) {
        Animation animation{{}, nan, nan};
        array channels;
        if (description["channels"].get(channels) != simdjson::SUCCESS) { animations.push_back(std::move(animation)); continue; }
        for (const element item : channels) {
            AnimationChannel channel;
            std::string_view path, interpolation;
            element sampler;
            const auto sampler_index = unsigned_of(item, "sampler");
            element target;
            if (item["target"].get(target) != simdjson::SUCCESS || !target.is_object()) { continue; }
            const auto node = unsigned_of(target, "node");
            if (!sampler_index || !node || *node > 0xffffffffu || target["path"].get(path) != simdjson::SUCCESS) { continue; }
            if (description["samplers"].at(*sampler_index).get(sampler) != simdjson::SUCCESS) { continue; }
            if (path == "translation") { channel.path = AnimationChannel::Path::Translation; }
            else if (path == "rotation") { channel.path = AnimationChannel::Path::Rotation; }
            else if (path == "scale") { channel.path = AnimationChannel::Path::Scale; }
            else { continue; }
            if (sampler["interpolation"].get(interpolation) != simdjson::SUCCESS) { interpolation = "LINEAR"; }
            if (interpolation == "STEP") { channel.interpolation = AnimationChannel::Interpolation::Step; }
            else if (interpolation == "CUBICSPLINE") { channel.interpolation = AnimationChannel::Interpolation::CubicSpline; }
            else if (interpolation != "LINEAR") { continue; }

            const auto input_index = unsigned_of(sampler, "input"), output_index = unsigned_of(sampler, "output");
            if (!input_index || !output_index) { continue; }
            std::size_t input_width = 0;
            auto input = accessors.read(*input_index, input_width);
            auto output = accessors.read(*output_index, channel.width);
            const std::size_t expected_width = channel.path == AnimationChannel::Path::Rotation ? 4 : 3;
            if (!input || !output || input->empty() || input_width != 1 || channel.width != expected_width) { continue; }
            const std::size_t per_keyframe = channel.interpolation == AnimationChannel::Interpolation::CubicSpline ? 3 : 1;
            if (output->size() != input->size() * per_keyframe * channel.width) { continue; }
            // times must be finite and ascending for sampling to make sense
            if (!std::ranges::all_of(*input, [](double time) { return std::isfinite(time); }) || !std::ranges::is_sorted(*input)) { continue; }
            channel.node = static_cast<std::uint32_t>(*node);
            channel.input = std::move(*input);
            channel.output = std::move(*output);
            animation.min_time = std::isnan(animation.min_time) ? channel.input.front() : std::min(animation.min_time, channel.input.front());
            animation.max_time = std::isnan(animation.max_time) ? channel.input.back() : std::max(animation.max_time, channel.input.back());
            animation.channels.push_back(std::move(channel));
        }
        animations.push_back(std::move(animation));
    }
    return animations;
}

}  // namespace nrgltf
