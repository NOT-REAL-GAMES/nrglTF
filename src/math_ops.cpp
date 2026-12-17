// SPDX-License-Identifier: Apache-2.0
//
// The math/ and type/ operations. Ints are 32-bit with two's complement wraparound, floats are
// doubles, vectors and matrices work per component, and matrices are column-major.
#include "math_ops.hpp"

#include <bit>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <random>
#include <unordered_map>

namespace nrgltf {

std::int32_t wrap_int32(double value) {
    if (!std::isfinite(value)) { return 0; }
    const double wrapped = std::fmod(std::trunc(value), 4294967296.0);
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(static_cast<std::int64_t>(wrapped)));
}

namespace {

using In = std::span<const Value>;
using Out = std::span<Value>;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

bool is_int(const Value& v) { return v.kind == TypeKind::Int; }
bool is_bool(const Value& v) { return v.kind == TypeKind::Bool; }
std::size_t count(const Value& v) { return component_count(v.kind); }

std::int32_t wrap(std::int64_t value) { return static_cast<std::int32_t>(static_cast<std::uint32_t>(value)); }

// minimum and maximum that return NaN when either side is NaN, and order -0 below +0
double min_of(double a, double b) {
    if (std::isnan(a) || std::isnan(b)) { return kNaN; }
    if (a == 0 && b == 0) { return std::signbit(a) ? a : b; }
    return a < b ? a : b;
}
double max_of(double a, double b) {
    if (std::isnan(a) || std::isnan(b)) { return kNaN; }
    if (a == 0 && b == 0) { return std::signbit(a) ? b : a; }
    return a > b ? a : b;
}

double sign_of(double a) { return std::isnan(a) || a == 0 ? a : (a > 0 ? 1.0 : -1.0); }

double power(double a, double b) {
    // unlike C, the specification gives NaN for a NaN exponent and for (+-1) to an infinite power
    if (std::isnan(b)) { return kNaN; }
    if (std::fabs(a) == 1 && std::isinf(b)) { return kNaN; }
    return std::pow(a, b);
}

double saturate(double a) { return min_of(max_of(a, 0.0), 1.0); }

/** out = f(a) per component, keeping a's type. */
template <typename F>
void unary(In in, Out out, F f) {
    out[0] = in[0];
    for (std::size_t i = 0; i < count(in[0]); ++i) { out[0].n[i] = f(in[0].n[i]); }
}

/** out = f(a, b) per component, keeping a's type. */
template <typename F>
void binary(In in, Out out, F f) {
    out[0] = in[0];
    for (std::size_t i = 0; i < count(in[0]); ++i) { out[0].n[i] = f(in[0].n[i], in[1].n[i]); }
}

template <typename F>
void ternary(In in, Out out, F f) {
    out[0] = in[0];
    for (std::size_t i = 0; i < count(in[0]); ++i) { out[0].n[i] = f(in[0].n[i], in[1].n[i], in[2].n[i]); }
}

template <typename F>
void compare(In in, Out out, F f) { out[0] = Value::of_bool(f(in[0].n[0], in[1].n[0])); }

Value vector_of(TypeKind kind, std::initializer_list<double> components) {
    Value v;
    v.kind = kind;
    std::size_t i = 0;
    for (const double c : components) { v.n[i++] = c; }
    return v;
}

std::size_t dimension(TypeKind kind) {
    switch (kind) {
        case TypeKind::Float2: case TypeKind::Float2x2: return 2;
        case TypeKind::Float3: case TypeKind::Float3x3: return 3;
        default: return 4;
    }
}

double length_of(const Value& v) {
    double sum = 0;
    for (std::size_t i = 0; i < count(v); ++i) { sum += v.n[i] * v.n[i]; }
    // hypot semantics: an infinite component wins over a NaN one
    for (std::size_t i = 0; i < count(v); ++i) { if (std::isinf(v.n[i])) { return std::numeric_limits<double>::infinity(); } }
    return std::sqrt(sum);
}

void cross3(const double* a, const double* b, double* out) {
    const double x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    out[0] = x; out[1] = y; out[2] = z;
}

double determinant(const double* m, std::size_t n) {
    if (n == 2) { return m[0] * m[3] - m[1] * m[2]; }
    if (n == 3) {
        return m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
    }
    double result = 0;
    for (std::size_t column = 0; column < 4; ++column) {
        double minor[9];
        std::size_t k = 0;
        for (std::size_t row = 1; row < 4; ++row) {
            for (std::size_t c = 0; c < 4; ++c) { if (c != column) { minor[k++] = m[row * 4 + c]; } }
        }
        result += (column % 2 == 0 ? 1.0 : -1.0) * m[column] * determinant(minor, 3);
    }
    return result;
}

/** Inverts an n-by-n matrix in place by Gauss-Jordan elimination; false when it is singular. */
bool invert(double* m, std::size_t n) {
    double a[16], inverse[16] = {};
    for (std::size_t i = 0; i < n * n; ++i) { a[i] = m[i]; }
    for (std::size_t i = 0; i < n; ++i) { inverse[i * n + i] = 1; }
    for (std::size_t column = 0; column < n; ++column) {
        std::size_t pivot = column;
        for (std::size_t row = column + 1; row < n; ++row) {
            if (std::fabs(a[row * n + column]) > std::fabs(a[pivot * n + column])) { pivot = row; }
        }
        if (a[pivot * n + column] == 0 || !std::isfinite(a[pivot * n + column])) { return false; }
        for (std::size_t c = 0; c < n; ++c) {
            std::swap(a[column * n + c], a[pivot * n + c]);
            std::swap(inverse[column * n + c], inverse[pivot * n + c]);
        }
        const double scale = 1.0 / a[column * n + column];
        for (std::size_t c = 0; c < n; ++c) { a[column * n + c] *= scale; inverse[column * n + c] *= scale; }
        for (std::size_t row = 0; row < n; ++row) {
            if (row == column) { continue; }
            const double factor = a[row * n + column];
            for (std::size_t c = 0; c < n; ++c) {
                a[row * n + c] -= factor * a[column * n + c];
                inverse[row * n + c] -= factor * inverse[column * n + c];
            }
        }
    }
    for (std::size_t i = 0; i < n * n; ++i) { m[i] = inverse[i]; }
    return true;
}

void quat_mul(const double* a, const double* b, double* out) {
    const double x = a[0] * b[3] + a[3] * b[0] + a[1] * b[2] - a[2] * b[1];
    const double y = a[1] * b[3] + a[3] * b[1] + a[2] * b[0] - a[0] * b[2];
    const double z = a[2] * b[3] + a[3] * b[2] + a[0] * b[1] - a[1] * b[0];
    const double w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
    out[0] = x; out[1] = y; out[2] = z; out[3] = w;
}

/** The rotation of a column-major 3x3 rotation matrix, as a quaternion. */
void quat_from_mat3(const double* m, double* out) {
    const double trace = m[0] + m[4] + m[8];
    if (trace > 0) {
        double root = std::sqrt(trace + 1.0);
        out[3] = 0.5 * root;
        root = 0.5 / root;
        out[0] = (m[5] - m[7]) * root;
        out[1] = (m[6] - m[2]) * root;
        out[2] = (m[1] - m[3]) * root;
    } else {
        std::size_t i = 0;
        if (m[4] > m[0]) { i = 1; }
        if (m[8] > m[i * 3 + i]) { i = 2; }
        const std::size_t j = (i + 1) % 3, k = (i + 2) % 3;
        double root = std::sqrt(m[i * 3 + i] - m[j * 3 + j] - m[k * 3 + k] + 1.0);
        out[i] = 0.5 * root;
        root = 0.5 / root;
        out[3] = (m[j * 3 + k] - m[k * 3 + j]) * root;
        out[j] = (m[j * 3 + i] + m[i * 3 + j]) * root;
        out[k] = (m[k * 3 + i] + m[i * 3 + k]) * root;
    }
}

void rotate_by_quat(const double* v, const double* q, double* out) {
    double a[3], b[3];
    cross3(q, v, a);
    cross3(q, a, b);
    for (std::size_t i = 0; i < 3; ++i) { out[i] = v[i] + 2 * (b[i] + q[3] * a[i]); }
}

bool close_to(double a, double b) { return std::fabs(a - b) < 1e-6; }

std::mt19937_64& random_engine() {
    static std::mt19937_64 engine{std::random_device{}()};
    return engine;
}

template <std::size_t N>
void combine(In in, Out out, TypeKind kind) {
    out[0].kind = kind;
    for (std::size_t i = 0; i < N; ++i) { out[0].n[i] = in[i].n[0]; }
}

void extract(In in, Out out) {
    for (std::size_t i = 0; i < out.size(); ++i) { out[i] = Value::of_float(in[0].n[i]); }
}

const std::unordered_map<std::string_view, PureFunction>& table() {
    static const std::unordered_map<std::string_view, PureFunction> functions = {
        // ---- constants ----
        {"math/E", [](In, Out out) { out[0] = Value::of_float(std::numbers::e); }},
        {"math/Pi", [](In, Out out) { out[0] = Value::of_float(std::numbers::pi); }},
        {"math/Tau", [](In, Out out) { out[0] = Value::of_float(2 * std::numbers::pi); }},
        {"math/Inf", [](In, Out out) { out[0] = Value::of_float(std::numeric_limits<double>::infinity()); }},
        {"math/NaN", [](In, Out out) { out[0] = Value::of_float(kNaN); }},
        {"math/random", [](In, Out out) { out[0] = Value::of_float(std::uniform_real_distribution<double>(0.0, 1.0)(random_engine())); }},

        // ---- arithmetic ----
        {"math/abs", [](In in, Out out) {
            if (is_int(in[0])) { out[0] = Value::of_int(wrap(std::llabs(static_cast<std::int64_t>(in[0].n[0])))); return; }
            unary(in, out, [](double a) { return std::fabs(a); });
        }},
        {"math/sign", [](In in, Out out) { unary(in, out, sign_of); }},
        {"math/trunc", [](In in, Out out) { unary(in, out, [](double a) { return std::trunc(a); }); }},
        {"math/floor", [](In in, Out out) { unary(in, out, [](double a) { return std::floor(a); }); }},
        {"math/ceil", [](In in, Out out) { unary(in, out, [](double a) { return std::ceil(a); }); }},
        {"math/round", [](In in, Out out) { unary(in, out, [](double a) { return std::round(a); }); }},
        {"math/fract", [](In in, Out out) { unary(in, out, [](double a) { return a - std::floor(a); }); }},
        {"math/neg", [](In in, Out out) {
            if (is_int(in[0])) { out[0] = Value::of_int(wrap(-static_cast<std::int64_t>(in[0].n[0]))); return; }
            unary(in, out, [](double a) { return -a; });
        }},
        {"math/add", [](In in, Out out) {
            if (is_int(in[0])) { out[0] = Value::of_int(wrap(static_cast<std::int64_t>(in[0].n[0]) + static_cast<std::int64_t>(in[1].n[0]))); return; }
            binary(in, out, [](double a, double b) { return a + b; });
        }},
        {"math/sub", [](In in, Out out) {
            if (is_int(in[0])) { out[0] = Value::of_int(wrap(static_cast<std::int64_t>(in[0].n[0]) - static_cast<std::int64_t>(in[1].n[0]))); return; }
            binary(in, out, [](double a, double b) { return a - b; });
        }},
        {"math/mul", [](In in, Out out) {
            if (is_int(in[0])) { out[0] = Value::of_int(wrap(static_cast<std::int64_t>(in[0].n[0]) * static_cast<std::int64_t>(in[1].n[0]))); return; }
            binary(in, out, [](double a, double b) { return a * b; });
        }},
        {"math/div", [](In in, Out out) {
            if (is_int(in[0])) {
                const auto a = static_cast<std::int64_t>(in[0].n[0]), b = static_cast<std::int64_t>(in[1].n[0]);
                out[0] = Value::of_int(b == 0 ? 0 : wrap(a / b));
                return;
            }
            binary(in, out, [](double a, double b) { return a / b; });
        }},
        {"math/rem", [](In in, Out out) {
            if (is_int(in[0])) {
                const auto a = static_cast<std::int64_t>(in[0].n[0]), b = static_cast<std::int64_t>(in[1].n[0]);
                out[0] = Value::of_int(b == 0 ? 0 : wrap(a % b));
                return;
            }
            binary(in, out, [](double a, double b) { return std::fmod(a, b); });
        }},
        {"math/min", [](In in, Out out) { binary(in, out, min_of); }},
        {"math/max", [](In in, Out out) { binary(in, out, max_of); }},
        {"math/clamp", [](In in, Out out) {
            ternary(in, out, [](double a, double b, double c) { return min_of(max_of(a, min_of(b, c)), max_of(b, c)); });
        }},
        {"math/saturate", [](In in, Out out) { unary(in, out, saturate); }},
        {"math/mix", [](In in, Out out) { ternary(in, out, [](double a, double b, double t) { return a + t * (b - a); }); }},
        {"math/smoothStep", [](In in, Out out) {
            ternary(in, out, [](double a, double b, double c) {
                const double t = saturate((c - min_of(a, b)) / std::fabs(b - a));
                return t * t * (3 - 2 * t);
            });
        }},

        // ---- comparison ----
        {"math/eq", [](In in, Out out) {
            bool equal = true;
            for (std::size_t i = 0; i < count(in[0]); ++i) { equal = equal && in[0].n[i] == in[1].n[i]; }
            out[0] = Value::of_bool(equal);
        }},
        {"math/lt", [](In in, Out out) { compare(in, out, [](double a, double b) { return a < b; }); }},
        {"math/le", [](In in, Out out) { compare(in, out, [](double a, double b) { return a <= b; }); }},
        {"math/gt", [](In in, Out out) { compare(in, out, [](double a, double b) { return a > b; }); }},
        {"math/ge", [](In in, Out out) { compare(in, out, [](double a, double b) { return a >= b; }); }},
        {"math/isNaN", [](In in, Out out) { out[0] = Value::of_bool(std::isnan(in[0].n[0])); }},
        {"math/isInf", [](In in, Out out) { out[0] = Value::of_bool(std::isinf(in[0].n[0])); }},
        {"ref/eq", [](In in, Out out) { out[0] = Value::of_bool(in[0].pointer == in[1].pointer); }},

        // ---- trigonometry and exponentials ----
        {"math/rad", [](In in, Out out) { unary(in, out, [](double a) { return a * std::numbers::pi / 180.0; }); }},
        {"math/deg", [](In in, Out out) { unary(in, out, [](double a) { return a * 180.0 / std::numbers::pi; }); }},
        {"math/sin", [](In in, Out out) { unary(in, out, [](double a) { return std::sin(a); }); }},
        {"math/cos", [](In in, Out out) { unary(in, out, [](double a) { return std::cos(a); }); }},
        {"math/tan", [](In in, Out out) { unary(in, out, [](double a) { return std::tan(a); }); }},
        {"math/asin", [](In in, Out out) { unary(in, out, [](double a) { return std::asin(a); }); }},
        {"math/acos", [](In in, Out out) { unary(in, out, [](double a) { return std::acos(a); }); }},
        {"math/atan", [](In in, Out out) { unary(in, out, [](double a) { return std::atan(a); }); }},
        {"math/atan2", [](In in, Out out) { binary(in, out, [](double a, double b) { return std::atan2(a, b); }); }},
        {"math/sinh", [](In in, Out out) { unary(in, out, [](double a) { return std::sinh(a); }); }},
        {"math/cosh", [](In in, Out out) { unary(in, out, [](double a) { return std::cosh(a); }); }},
        {"math/tanh", [](In in, Out out) { unary(in, out, [](double a) { return std::tanh(a); }); }},
        {"math/asinh", [](In in, Out out) { unary(in, out, [](double a) { return std::asinh(a); }); }},
        {"math/acosh", [](In in, Out out) { unary(in, out, [](double a) { return std::acosh(a); }); }},
        {"math/atanh", [](In in, Out out) { unary(in, out, [](double a) { return std::atanh(a); }); }},
        {"math/exp", [](In in, Out out) { unary(in, out, [](double a) { return std::exp(a); }); }},
        {"math/log", [](In in, Out out) { unary(in, out, [](double a) { return std::log(a); }); }},
        {"math/log2", [](In in, Out out) { unary(in, out, [](double a) { return std::log2(a); }); }},
        {"math/log10", [](In in, Out out) { unary(in, out, [](double a) { return std::log10(a); }); }},
        {"math/sqrt", [](In in, Out out) { unary(in, out, [](double a) { return std::sqrt(a); }); }},
        {"math/cbrt", [](In in, Out out) { unary(in, out, [](double a) { return std::cbrt(a); }); }},
        {"math/pow", [](In in, Out out) { binary(in, out, power); }},

        // ---- vectors ----
        {"math/length", [](In in, Out out) { out[0] = Value::of_float(length_of(in[0])); }},
        {"math/normalize", [](In in, Out out) {
            const double length = length_of(in[0]);
            const bool valid = length != 0 && std::isfinite(length);
            out[0] = in[0];
            for (std::size_t i = 0; i < count(in[0]); ++i) { out[0].n[i] = valid ? in[0].n[i] / length : 0.0; }
            out[1] = Value::of_bool(valid);
        }},
        {"math/dot", [](In in, Out out) {
            double sum = 0;
            for (std::size_t i = 0; i < count(in[0]); ++i) { sum += in[0].n[i] * in[1].n[i]; }
            out[0] = Value::of_float(sum);
        }},
        {"math/cross", [](In in, Out out) { out[0].kind = TypeKind::Float3; cross3(in[0].n.data(), in[1].n.data(), out[0].n.data()); }},
        {"math/rotate2D", [](In in, Out out) {
            const double c = std::cos(in[1].n[0]), s = std::sin(in[1].n[0]);
            out[0] = vector_of(TypeKind::Float2, {in[0].n[0] * c - in[0].n[1] * s, in[0].n[0] * s + in[0].n[1] * c});
        }},
        {"math/rotate3D", [](In in, Out out) { out[0].kind = TypeKind::Float3; rotate_by_quat(in[0].n.data(), in[1].n.data(), out[0].n.data()); }},
        {"math/transform", [](In in, Out out) {
            const std::size_t n = dimension(in[0].kind);
            out[0].kind = in[0].kind;
            for (std::size_t row = 0; row < n; ++row) {
                double sum = 0;
                for (std::size_t column = 0; column < n; ++column) { sum += in[1].n[column * n + row] * in[0].n[column]; }
                out[0].n[row] = sum;
            }
        }},
        {"math/slerp", [](In in, Out out) {
            // spherical interpolation of direction with linear interpolation of length
            const Value &a = in[0], &b = in[1];
            const double t = in[2].n[0], threshold = 1e-6;
            const std::size_t n = count(a);
            out[0] = a;
            const auto lerp = [&] { for (std::size_t i = 0; i < n; ++i) { out[0].n[i] = (1 - t) * a.n[i] + t * b.n[i]; } };
            const double length_a = length_of(a), length_b = length_of(b);
            if (length_a <= threshold || length_b <= threshold) { lerp(); return; }
            const double length = (1 - t) * length_a + t * length_b;
            double ua[3] = {}, ub[3] = {};
            for (std::size_t i = 0; i < n; ++i) { ua[i] = a.n[i] / length_a; ub[i] = b.n[i] / length_b; }
            const double d = min_of(max_of(ua[0] * ub[0] + ua[1] * ub[1] + ua[2] * ub[2], -1.0), 1.0);
            if (n == 2) {
                double theta = std::acos(d);
                if (ua[0] * ub[1] - ua[1] * ub[0] < 0) { theta = -theta; }
                out[0].n[0] = (ua[0] * std::cos(t * theta) - ua[1] * std::sin(t * theta)) * length;
                out[0].n[1] = (ua[0] * std::sin(t * theta) + ua[1] * std::cos(t * theta)) * length;
                return;
            }
            if (1 - d <= threshold) { lerp(); return; }
            double axis[3];
            if (1 + d <= threshold) {
                // opposite directions: any axis perpendicular to a
                if (std::fabs(ua[0]) <= std::fabs(ua[1]) && std::fabs(ua[0]) <= std::fabs(ua[2])) { axis[0] = 0; axis[1] = -ua[2]; axis[2] = ua[1]; }
                else if (std::fabs(ua[1]) <= std::fabs(ua[2])) { axis[0] = -ua[2]; axis[1] = 0; axis[2] = ua[0]; }
                else { axis[0] = -ua[1]; axis[1] = ua[0]; axis[2] = 0; }
            } else {
                cross3(ua, ub, axis);
            }
            const double axis_length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
            const double angle = t * std::acos(d), s = std::sin(angle / 2);
            const double q[4] = {axis[0] / axis_length * s, axis[1] / axis_length * s, axis[2] / axis_length * s, std::cos(angle / 2)};
            double rotated[3];
            rotate_by_quat(ua, q, rotated);
            for (std::size_t i = 0; i < 3; ++i) { out[0].n[i] = rotated[i] * length; }
        }},

        // ---- matrices ----
        {"math/transpose", [](In in, Out out) {
            const std::size_t n = dimension(in[0].kind);
            out[0].kind = in[0].kind;
            for (std::size_t r = 0; r < n; ++r) { for (std::size_t c = 0; c < n; ++c) { out[0].n[r * n + c] = in[0].n[c * n + r]; } }
        }},
        {"math/determinant", [](In in, Out out) { out[0] = Value::of_float(determinant(in[0].n.data(), dimension(in[0].kind))); }},
        {"math/inverse", [](In in, Out out) {
            const std::size_t n = dimension(in[0].kind);
            out[0] = in[0];
            const double det = determinant(in[0].n.data(), n);
            bool valid = std::isfinite(det) && det != 0 && invert(out[0].n.data(), n);
            for (std::size_t i = 0; valid && i < n * n; ++i) { valid = std::isfinite(out[0].n[i]); }
            if (!valid) { out[0].n.fill(0.0); }
            out[1] = Value::of_bool(valid);
        }},
        {"math/matMul", [](In in, Out out) {
            const std::size_t n = dimension(in[0].kind);
            out[0].kind = in[0].kind;
            for (std::size_t c = 0; c < n; ++c) {
                for (std::size_t r = 0; r < n; ++r) {
                    double sum = 0;
                    for (std::size_t k = 0; k < n; ++k) { sum += in[0].n[k * n + r] * in[1].n[c * n + k]; }
                    out[0].n[c * n + r] = sum;
                }
            }
        }},
        {"math/matCompose", [](In in, Out out) {
            const double *t = in[0].n.data(), *q = in[1].n.data(), *s = in[2].n.data();
            const double x2 = q[0] + q[0], y2 = q[1] + q[1], z2 = q[2] + q[2];
            const double xx = q[0] * x2, yx = q[1] * x2, yy = q[1] * y2, zx = q[2] * x2, zy = q[2] * y2, zz = q[2] * z2;
            const double wx = q[3] * x2, wy = q[3] * y2, wz = q[3] * z2;
            out[0].kind = TypeKind::Float4x4;
            out[0].n = {(1 - yy - zz) * s[0], (yx + wz) * s[0], (zx - wy) * s[0], 0,
                        (yx - wz) * s[1], (1 - xx - zz) * s[1], (zy + wx) * s[1], 0,
                        (zx + wy) * s[2], (zy - wx) * s[2], (1 - xx - yy) * s[2], 0,
                        t[0], t[1], t[2], 1};
        }},
        {"math/matDecompose", [](In in, Out out) {
            const double* m = in[0].n.data();
            out[0] = vector_of(TypeKind::Float3, {m[12], m[13], m[14]});
            out[1] = vector_of(TypeKind::Float4, {0, 0, 0, 1});
            double scale[3];
            for (std::size_t c = 0; c < 3; ++c) { scale[c] = std::sqrt(m[c * 4] * m[c * 4] + m[c * 4 + 1] * m[c * 4 + 1] + m[c * 4 + 2] * m[c * 4 + 2]); }
            out[2] = vector_of(TypeKind::Float3, {scale[0], scale[1], scale[2]});
            for (const double s : scale) { if (!std::isfinite(s) || s == 0) { return; } }
            double basis[9];
            for (std::size_t c = 0; c < 3; ++c) { for (std::size_t r = 0; r < 3; ++r) { basis[c * 3 + r] = m[c * 4 + r] / scale[c]; } }
            if (determinant(basis, 3) <= 0) {
                // a mirrored basis: flip every axis so that a pure rotation is left
                for (double& b : basis) { b = -b; }
                out[2] = vector_of(TypeKind::Float3, {-scale[0], -scale[1], -scale[2]});
            }
            quat_from_mat3(basis, out[1].n.data());
        }},

        // ---- quaternions (x, y, z, w) ----
        {"math/quatConjugate", [](In in, Out out) { out[0] = vector_of(TypeKind::Float4, {-in[0].n[0], -in[0].n[1], -in[0].n[2], in[0].n[3]}); }},
        {"math/quatMul", [](In in, Out out) { out[0].kind = TypeKind::Float4; quat_mul(in[0].n.data(), in[1].n.data(), out[0].n.data()); }},
        {"math/quatAngleBetween", [](In in, Out out) {
            const double dot = in[0].n[0] * in[1].n[0] + in[0].n[1] * in[1].n[1] + in[0].n[2] * in[1].n[2] + in[0].n[3] * in[1].n[3];
            out[0] = Value::of_float(2 * std::acos(dot));
        }},
        {"math/quatFromAxisAngle", [](In in, Out out) {
            const double s = std::sin(in[1].n[0] / 2);
            out[0] = vector_of(TypeKind::Float4, {in[0].n[0] * s, in[0].n[1] * s, in[0].n[2] * s, std::cos(in[1].n[0] / 2)});
        }},
        {"math/quatToAxisAngle", [](In in, Out out) {
            const double* q = in[0].n.data();
            if (close_to(q[3], 0)) { out[0] = vector_of(TypeKind::Float3, {1, 0, 0}); out[1] = Value::of_float(0); return; }
            const double s = std::sqrt(1 - q[3] * q[3]);
            out[0] = vector_of(TypeKind::Float3, {q[0] / s, q[1] / s, q[2] / s});
            out[1] = Value::of_float(2 * std::acos(q[3]));
        }},
        {"math/quatFromDirections", [](In in, Out out) {
            const double *a = in[0].n.data(), *b = in[1].n.data();
            const double c = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
            if (close_to(c, 1)) { out[0] = vector_of(TypeKind::Float4, {0, 0, 0, 1}); return; }
            if (close_to(c, -1)) {
                double p[3];
                if (std::fabs(a[0]) < std::fabs(a[1])) { p[0] = 0; p[1] = -a[2]; p[2] = a[1]; } else { p[0] = -a[2]; p[1] = 0; p[2] = a[0]; }
                const double length = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
                out[0] = vector_of(TypeKind::Float4, {p[0] / length, p[1] / length, p[2] / length, 0});
                return;
            }
            double axis[3];
            cross3(a, b, axis);
            const double length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
            const double s = std::sqrt(0.5 - 0.5 * c);
            out[0] = vector_of(TypeKind::Float4, {axis[0] / length * s, axis[1] / length * s, axis[2] / length * s, std::sqrt(0.5 + 0.5 * c)});
        }},
        {"math/quatFromUpForward", [](In in, Out out) {
            const double *up = in[0].n.data(), *forward = in[1].n.data();
            double right[3];
            cross3(up, forward, right);
            if (std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]) < 1e-6) {
                const double ax = std::fabs(forward[0]), ay = std::fabs(forward[1]), az = std::fabs(forward[2]);
                const double arbitrary[3] = {ax <= ay && ax <= az ? 1.0 : 0.0, !(ax <= ay && ax <= az) && ay <= ax && ay <= az ? 1.0 : 0.0,
                                             !(ax <= ay && ax <= az) && !(ay <= ax && ay <= az) ? 1.0 : 0.0};
                cross3(arbitrary, forward, right);
            }
            const double right_length = std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
            if (right_length > 0) { for (double& r : right) { r /= right_length; } }
            double true_up[3];
            cross3(forward, right, true_up);
            const double m[9] = {right[0], right[1], right[2], true_up[0], true_up[1], true_up[2], forward[0], forward[1], forward[2]};
            out[0].kind = TypeKind::Float4;
            quat_from_mat3(m, out[0].n.data());
            const double length = std::sqrt(out[0].n[0] * out[0].n[0] + out[0].n[1] * out[0].n[1] + out[0].n[2] * out[0].n[2] + out[0].n[3] * out[0].n[3]);
            if (length > 0) { for (std::size_t i = 0; i < 4; ++i) { out[0].n[i] /= length; } }
        }},
        {"math/quatSlerp", [](In in, Out out) {
            const double* a = in[0].n.data();
            double b[4] = {in[1].n[0], in[1].n[1], in[1].n[2], in[1].n[3]};
            const double t = in[2].n[0];
            double cosine = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
            if (cosine < 0) { cosine = -cosine; for (double& c : b) { c = -c; } }
            double scale_a = 1 - t, scale_b = t;
            if (1 - cosine > 1e-6) {
                const double omega = std::acos(cosine), sine = std::sin(omega);
                scale_a = std::sin((1 - t) * omega) / sine;
                scale_b = std::sin(t * omega) / sine;
            }
            out[0].kind = TypeKind::Float4;
            for (std::size_t i = 0; i < 4; ++i) { out[0].n[i] = scale_a * a[i] + scale_b * b[i]; }
        }},

        // ---- colour ----
        {"math/rgbToOkLCh", [](In in, Out out) {
            const double r = in[0].n[0], g = in[1].n[0], b = in[2].n[0];
            const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
            const double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
            const double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
            const double lightness = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s;
            const double ok_a = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
            const double ok_b = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
            out[0] = Value::of_float(lightness);
            out[1] = Value::of_float(std::sqrt(ok_a * ok_a + ok_b * ok_b));
            out[2] = Value::of_float(std::atan2(ok_b, ok_a));
        }},
        {"math/rgbFromOkLCh", [](In in, Out out) {
            const double lightness = in[0].n[0], ok_a = in[1].n[0] * std::cos(in[2].n[0]), ok_b = in[1].n[0] * std::sin(in[2].n[0]);
            const auto cube = [](double v) { return v * v * v; };
            const double l = cube(lightness + 0.3963377774 * ok_a + 0.2158037573 * ok_b);
            const double m = cube(lightness - 0.1055613458 * ok_a - 0.0638541728 * ok_b);
            const double s = cube(lightness - 0.0894841775 * ok_a - 1.2914855480 * ok_b);
            out[0] = Value::of_float(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s);
            out[1] = Value::of_float(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s);
            out[2] = Value::of_float(-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s);
        }},

        // ---- combine and extract ----
        {"math/combine2", [](In in, Out out) { combine<2>(in, out, TypeKind::Float2); }},
        {"math/combine3", [](In in, Out out) { combine<3>(in, out, TypeKind::Float3); }},
        {"math/combine4", [](In in, Out out) { combine<4>(in, out, TypeKind::Float4); }},
        {"math/combine2x2", [](In in, Out out) { combine<4>(in, out, TypeKind::Float2x2); }},
        {"math/combine3x3", [](In in, Out out) { combine<9>(in, out, TypeKind::Float3x3); }},
        {"math/combine4x4", [](In in, Out out) { combine<16>(in, out, TypeKind::Float4x4); }},
        {"math/extract2", extract}, {"math/extract3", extract}, {"math/extract4", extract},
        {"math/extract2x2", extract}, {"math/extract3x3", extract}, {"math/extract4x4", extract},

        // ---- booleans and bits ----
        {"math/not", [](In in, Out out) {
            out[0] = is_bool(in[0]) ? Value::of_bool(!in[0].as_bool()) : Value::of_int(~in[0].as_int());
        }},
        {"math/and", [](In in, Out out) {
            out[0] = is_bool(in[0]) ? Value::of_bool(in[0].as_bool() && in[1].as_bool()) : Value::of_int(in[0].as_int() & in[1].as_int());
        }},
        {"math/or", [](In in, Out out) {
            out[0] = is_bool(in[0]) ? Value::of_bool(in[0].as_bool() || in[1].as_bool()) : Value::of_int(in[0].as_int() | in[1].as_int());
        }},
        {"math/xor", [](In in, Out out) {
            out[0] = is_bool(in[0]) ? Value::of_bool(in[0].as_bool() != in[1].as_bool()) : Value::of_int(in[0].as_int() ^ in[1].as_int());
        }},
        // shifts use the low five bits of the count
        {"math/asr", [](In in, Out out) { out[0] = Value::of_int(in[0].as_int() >> (in[1].as_int() & 31)); }},
        {"math/lsl", [](In in, Out out) {
            out[0] = Value::of_int(static_cast<std::int32_t>(static_cast<std::uint32_t>(in[0].as_int()) << (in[1].as_int() & 31)));
        }},
        {"math/clz", [](In in, Out out) { out[0] = Value::of_int(std::countl_zero(static_cast<std::uint32_t>(in[0].as_int()))); }},
        {"math/ctz", [](In in, Out out) { out[0] = Value::of_int(std::countr_zero(static_cast<std::uint32_t>(in[0].as_int()))); }},
        {"math/popcnt", [](In in, Out out) { out[0] = Value::of_int(std::popcount(static_cast<std::uint32_t>(in[0].as_int()))); }},

        // ---- type conversion ----
        {"type/boolToInt", [](In in, Out out) { out[0] = Value::of_int(in[0].as_bool() ? 1 : 0); }},
        {"type/boolToFloat", [](In in, Out out) { out[0] = Value::of_float(in[0].as_bool() ? 1.0 : 0.0); }},
        {"type/intToBool", [](In in, Out out) { out[0] = Value::of_bool(in[0].n[0] != 0); }},
        {"type/intToFloat", [](In in, Out out) { out[0] = Value::of_float(in[0].n[0]); }},
        {"type/floatToBool", [](In in, Out out) { out[0] = Value::of_bool(!std::isnan(in[0].n[0]) && in[0].n[0] != 0); }},
        {"type/floatToInt", [](In in, Out out) { out[0] = Value::of_int(wrap_int32(in[0].n[0])); }},
    };
    return functions;
}

}  // namespace

PureFunction find_pure_function(std::string_view op) {
    const auto found = table().find(op);
    return found == table().end() ? nullptr : found->second;
}

}  // namespace nrgltf
