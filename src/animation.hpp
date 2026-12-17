// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nrgltf {

struct AnimationChannel {
    enum class Path : std::uint8_t { Translation, Rotation, Scale };
    enum class Interpolation : std::uint8_t { Linear, Step, CubicSpline };

    std::uint32_t node = 0;
    Path path = Path::Translation;
    Interpolation interpolation = Interpolation::Linear;
    /** Keyframe times in seconds, ascending. */
    std::vector<double> input;
    /** `width` numbers per element; a cubic spline has three elements per keyframe (in-tangent, value, out-tangent). */
    std::vector<double> output;
    std::size_t width = 3;

    /** The value at `time`, clamped to the first and last keyframe. Writes `width` numbers. */
    void sample(double time, double* out) const;
};

struct Animation {
    std::vector<AnimationChannel> channels;
    /** The earliest and latest keyframe time of any channel; NaN when there is no channel. */
    double min_time, max_time;
};

/** Returns the bytes of a buffer given by a relative URI, or nullopt when it cannot be had. */
using BufferLoader = std::function<std::optional<std::string>(std::string_view uri)>;

/**
 * Reads the animations of glTF JSON. One entry is returned per animation, so indices match the
 * file. Channels that move a node's translation, rotation or scale are kept; a channel that
 * targets anything else (such as morph target weights), or whose data cannot be read, is left
 * out. `binary` is the BIN chunk of a .glb; buffers with a `data:` URI are decoded, and other
 * URIs are asked of `load` when it is given.
 */
std::vector<Animation> read_animations(std::string_view gltf_json, std::string_view binary, const BufferLoader& load = {});

/** The BIN chunk of a .glb, or an empty view when there is none or the data is not a .glb. */
std::string_view glb_binary_of(std::string_view data);

}  // namespace nrgltf
