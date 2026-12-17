// SPDX-License-Identifier: Apache-2.0
#include "runtime.hpp"

#include "templates.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <random>
#include <unordered_map>

namespace nrgltf {
namespace {

std::string event_ref(std::size_t index) { return std::format("/extensions/KHR_interactivity/events/{}", index); }
std::string delay_ref(std::uint64_t index) { return std::format("/extensions/KHR_interactivity/delays/{}", index); }

/** A configuration list of 32-bit integers without duplicates, or nothing when any item is not one. */
std::vector<std::int32_t> integer_cases(const std::vector<ConfigurationItem>* items) {
    std::vector<std::int32_t> cases;
    if (items == nullptr) { return cases; }
    for (const ConfigurationItem& item : *items) {
        const double* number = std::get_if<double>(&item);
        if (number == nullptr || *number != std::floor(*number) || *number < -2147483648.0 || *number > 2147483647.0) { return {}; }
        const auto value = static_cast<std::int32_t>(*number);
        if (std::ranges::find(cases, value) == cases.end()) { cases.push_back(value); }
    }
    return cases;
}

/** The y of the cubic Bezier easing curve through (0,0), p1, p2 and (1,1) at the given x. */
double cubic_bezier_ease(double x, const double* p1, const double* p2) {
    const double cx = 3 * p1[0], bx = 3 * (p2[0] - p1[0]) - cx, ax = 1 - cx - bx;
    const double cy = 3 * p1[1], by = 3 * (p2[1] - p1[1]) - cy, ay = 1 - cy - by;
    const auto sample_x = [&](double s) { return ((ax * s + bx) * s + cx) * s; };
    const auto sample_y = [&](double s) { return ((ay * s + by) * s + cy) * s; };
    if (x <= 0) { return 0; }
    if (x >= 1) { return 1; }
    double s = x;
    for (int i = 0; i < 8; ++i) {
        const double error = sample_x(s) - x;
        if (std::fabs(error) < 1e-7) { return sample_y(s); }
        const double derivative = (3 * ax * s + 2 * bx) * s + cx;
        if (std::fabs(derivative) < 1e-7) { break; }
        s -= error / derivative;
    }
    double low = 0, high = 1;
    s = x;
    while (low < high) {
        const double sampled = sample_x(s);
        if (std::fabs(sampled - x) < 1e-7) { break; }
        if (sampled < x) { low = s; } else { high = s; }
        const double next = (high + low) / 2;
        if (next == s) { break; }
        s = next;
    }
    return sample_y(s);
}

Value slerp_quaternion(const Value& from, const Value& to, double t) {
    static const PureFunction slerp = find_pure_function("math/quatSlerp");
    const Value in[3] = {from, to, Value::of_float(t)};
    Value out[1];
    slerp(std::span<const Value>(in), std::span<Value>(out));
    return out[0];
}

std::string format_number(double value) {
    if (std::isnan(value)) { return "NaN"; }
    if (std::isinf(value)) { return value > 0 ? "Infinity" : "-Infinity"; }
    return std::format("{}", value);
}

std::string format_value(const Value& value) {
    switch (value.kind) {
        case TypeKind::Bool: return value.as_bool() ? "true" : "false";
        case TypeKind::Int: return std::format("{}", value.as_int());
        case TypeKind::Ref: return value.pointer ? *value.pointer : "null";
        case TypeKind::Custom: return "custom";
        default: break;
    }
    const std::size_t count = component_count(value.kind);
    if (count == 1) { return format_number(value.n[0]); }
    std::string text = "[";
    for (std::size_t i = 0; i < count; ++i) { text += (i == 0 ? "" : ", ") + format_number(value.n[i]); }
    return text + "]";
}

std::mt19937& random_engine() {
    static std::mt19937 engine{std::random_device{}()};
    return engine;
}

}  // namespace

Runtime::Runtime(const Graph& graph, ObjectModel* objects, std::span<const Animation> animations, const UiData* ui, const LinkData* links,
                 SharedValues* shared)
    : graph_(graph), objects_(objects), animations_(animations), playbacks_(animations.size()), ui_(ui), links_(links),
      shared_(shared != nullptr ? shared : &own_shared_) {
    if (links_ != nullptr) {
        asset_states_.resize(links_->assets.size(), LoadState::Unloaded);
        // an initial value only applies when the host holds none of that name and type yet
        for (const LinkData::Shared& entry : links_->shared) {
            if (entry.kind != TypeKind::Custom) { shared_->try_emplace({entry.name, entry.kind}, entry.initial); }
        }
    }
    static const std::unordered_map<std::string_view, Op> kOps = {
        {"math/switch", Op::MathSwitch}, {"math/quatFromAngles", Op::QuatFromAngles}, {"math/select", Op::MathSelect}, {"variable/get", Op::VariableGet},
        {"pointer/get", Op::PointerGet}, {"event/onStart", Op::OnStart}, {"event/onTick", Op::OnTick},
        {"event/receive", Op::Receive}, {"event/send", Op::Send}, {"event/stopPropagation", Op::StopPropagation},
        {"flow/branch", Op::Branch}, {"flow/cancelDelay", Op::CancelDelay}, {"flow/doN", Op::DoN}, {"flow/for", Op::For},
        {"flow/multiGate", Op::MultiGate}, {"flow/sequence", Op::Sequence}, {"flow/setDelay", Op::SetDelay},
        {"flow/switch", Op::Switch}, {"flow/throttle", Op::Throttle}, {"flow/waitAll", Op::WaitAll}, {"flow/while", Op::While},
        {"debug/log", Op::Log}, {"variable/set", Op::VariableSet}, {"variable/interpolate", Op::VariableInterpolate},
        {"pointer/set", Op::PointerSet}, {"pointer/interpolate", Op::PointerInterpolate},
        {"animation/start", Op::AnimationStart}, {"animation/stop", Op::AnimationStop}, {"animation/stopAt", Op::AnimationStopAt},
    };

    if (objects_ != nullptr) {
        if (const auto count = objects_->get("/extensions/NRG_interactivity_input/actions.length"); count && count->as_int() > 0) {
            input_now_.resize(static_cast<std::size_t>(count->as_int()));
            input_frame_ = input_now_;
        }
    }

    for (const Variable& variable : graph_.variables) {
        variables_.push_back(Value::from_literal(variable.initial, graph_.types[variable.initial.type]));
    }

    states_.resize(graph_.nodes.size());
    for (std::uint32_t index = 0; index < graph_.nodes.size(); ++index) {
        const Node& node = graph_.nodes[index];
        const Declaration& declaration = graph_.declarations[node.declaration];
        NodeState& state = states_[index];
        for (const NodeOutput& output : node.outputs) { state.outputs.push_back(Value::default_of(output.kind)); }

        if (declaration.extension == "NRG_interactivity_input") {
            // an action that is missing, not a whole number or out of range leaves the node inert
            const auto action = integer_cases(configuration(index, "action"));
            const bool valid = action.size() == 1 && configuration(index, "action")->size() == 1 && action.front() >= 0
                && static_cast<std::size_t>(action.front()) < input_now_.size();
            state.counter = valid ? action.front() : -1;
            if (declaration.op == "event/onInputPressed") { state.op = Op::InputPressed; }
            else if (declaration.op == "event/onInputReleased") { state.op = Op::InputReleased; }
            else if (declaration.op == "input/get") { state.op = Op::InputGet; }
            if (state.op != Op::InputGet) {
                set_output(index, "controllerIndex", Value::of_int(-1));
                // each action has a pressed and a released event of its own, after the graph's and the lifecycle events
                const std::size_t slot = graph_.events.size() + 2 + 2 * static_cast<std::size_t>(std::max<std::int64_t>(state.counter, 0));
                if (valid) { set_output(index, "event", Value::of_ref(event_ref(slot + (state.op == Op::InputReleased ? 1 : 0)))); }
            } else {
                set_output(index, "pressed", Value::of_bool(false));
                Value zero;
                zero.kind = TypeKind::Float2;
                set_output(index, "value", zero);
            }
            continue;
        }
        if (declaration.extension == "NRG_interactivity_ui") {
            if (declaration.op == "ui/showLine") { state.op = Op::ShowLine; }
            else if (declaration.op == "ui/showChoices") { state.op = Op::ShowChoices; set_output(index, "choice", Value::of_int(-1)); }
            else if (declaration.op == "ui/showPrompt") { state.op = Op::ShowPrompt; state.counter = -1; }
            continue;
        }
        if (declaration.extension == "NRG_interactivity_scene") {
            if (declaration.op == "scene/load") { state.op = Op::SceneLoad; }
            else if (declaration.op == "scene/switch") { state.op = Op::SceneSwitch; }
            else if (declaration.op == "scene/getShared" || declaration.op == "scene/setShared") {
                // the node works on one declared value, and only with the socket type that value has; otherwise it is inert
                const bool reads = declaration.op == "scene/getShared";
                const auto chosen = integer_cases(configuration(index, "shared"));
                state.counter = -1;
                if (links_ != nullptr && chosen.size() == 1 && configuration(index, "shared")->size() == 1 && chosen.front() >= 0
                    && static_cast<std::size_t>(chosen.front()) < links_->shared.size()) {
                    const TypeKind kind = links_->shared[static_cast<std::size_t>(chosen.front())].kind;
                    bool typed = false;
                    if (reads) {
                        const auto found = std::ranges::find(node.outputs, std::string_view("value"), &NodeOutput::id);
                        typed = found != node.outputs.end() && found->kind == kind;
                    } else {
                        const auto found = std::ranges::find(node.inputs, std::string_view("value"), &NodeInput::id);
                        typed = found != node.inputs.end() && found->kind == kind;
                    }
                    if (kind != TypeKind::Custom && typed) { state.counter = chosen.front(); }
                }
                state.op = reads ? Op::SharedGet : Op::SharedSet;
            }
            continue;
        }
        // any other operation of an extension is not run by this runtime; the specification makes it a no-op
        if (declaration.operation == nullptr) { continue; }
        if (const auto found = kOps.find(declaration.op); found != kOps.end()) {
            state.op = found->second;
        } else if ((state.pure = find_pure_function(declaration.op)) != nullptr) {
            state.op = Op::Pure;
        }

        for (const NodeFlow& flow : node.flows) { state.sorted_flows.push_back(flow.id); }
        std::ranges::sort(state.sorted_flows);

        switch (state.op) {
            case Op::OnStart: set_output(index, "event", Value::of_ref(event_ref(graph_.events.size()))); break;
            case Op::OnTick:
                set_output(index, "event", Value::of_ref(event_ref(graph_.events.size() + 1)));
                tick_nodes_.push_back(index);
                state.number = std::numeric_limits<double>::quiet_NaN();
                break;
            case Op::Receive: {
                const auto event = static_cast<std::size_t>(std::get<double>(configuration(index, "event")->front()));
                state.counter = static_cast<std::int64_t>(event);
                for (const EventValue& value : graph_.events[event].values) {
                    set_output(index, value.id, Value::from_literal(value.initial, graph_.types[value.initial.type]));
                }
                set_output(index, "event", Value::of_ref(event_ref(event + 2)));
                break;
            }
            case Op::Send:
                state.counter = static_cast<std::int64_t>(std::get<double>(configuration(index, "event")->front()));
                break;
            case Op::DoN: set_output(index, "currentCount", Value::of_int(0)); break;
            case Op::QuatFromAngles: {
                // anything but one of the six axis orders falls back to the default, "yxz"
                const auto* order = configuration(index, "order");
                const std::string* text = order != nullptr && order->size() == 1 ? std::get_if<std::string>(&order->front()) : nullptr;
                static constexpr std::string_view kOrders[] = {"xyz", "xzy", "yxz", "yzx", "zxy", "zyx"};
                const bool listed = text != nullptr && std::ranges::find(kOrders, std::string_view(*text)) != std::end(kOrders);
                const std::string_view chosen = listed ? std::string_view(*text) : std::string_view("yxz");
                for (const char axis : chosen) { state.list.push_back(axis - 'x'); }
                break;
            }
            case Op::For: {
                const auto initial = integer_cases(configuration(index, "initialIndex"));
                state.counter = initial.size() == 1 ? initial.front() : 0;
                set_output(index, "index", Value::of_int(static_cast<std::int32_t>(state.counter)));
                break;
            }
            case Op::MultiGate: {
                const auto* random = configuration(index, "isRandom");
                const auto* loop = configuration(index, "isLoop");
                const bool* is_random = random != nullptr ? std::get_if<bool>(&random->front()) : nullptr;
                const bool* is_loop = loop != nullptr ? std::get_if<bool>(&loop->front()) : nullptr;
                // both must be valid, or both fall back to their defaults
                const bool valid = (random == nullptr || is_random != nullptr) && (loop == nullptr || is_loop != nullptr);
                state.flag_a = valid && is_random != nullptr && *is_random;
                state.flag_b = valid && is_loop != nullptr && *is_loop;
                for (std::size_t i = 0; i < node.flows.size(); ++i) { state.list.push_back(static_cast<std::int32_t>(i)); }
                state.counter = state.flag_a && !state.list.empty()
                    ? std::uniform_int_distribution<std::int64_t>(0, static_cast<std::int64_t>(state.list.size()) - 1)(random_engine()) : 0;
                set_output(index, "lastIndex", Value::of_int(-1));
                break;
            }
            case Op::SetDelay: set_output(index, "lastDelay", Value::of_ref(std::nullopt)); break;
            case Op::Switch: case Op::MathSwitch: state.cases = integer_cases(configuration(index, "cases")); break;
            case Op::Throttle:
                state.number = std::numeric_limits<double>::quiet_NaN();
                set_output(index, "lastRemainingTime", Value::of_float(state.number));
                break;
            case Op::WaitAll: {
                const auto count = integer_cases(configuration(index, "inputFlows"));
                const std::int32_t inputs = count.size() == 1 && count.front() >= 0 && count.front() <= 64 ? count.front() : 0;
                state.counter = inputs;
                for (std::int32_t i = 0; i < inputs; ++i) { state.list.push_back(i); }
                set_output(index, "remainingInputs", Value::of_int(inputs));
                break;
            }
            case Op::VariableGet: case Op::VariableInterpolate:
                state.counter = static_cast<std::int64_t>(std::get<double>(configuration(index, "variable")->front()));
                if (state.op == Op::VariableInterpolate) { state.flag_a = std::get<bool>(configuration(index, "useSlerp")->front()); }
                break;
            case Op::VariableSet:
                for (const ConfigurationItem& item : *configuration(index, "variables")) { state.list.push_back(static_cast<std::int32_t>(std::get<double>(item))); }
                break;
            default: break;
        }
    }
}

const std::vector<ConfigurationItem>* Runtime::configuration(std::uint32_t node, std::string_view id) const {
    const auto& entries = graph_.nodes[node].configuration;
    const auto found = std::ranges::find(entries, id, &NodeConfiguration::id);
    return found == entries.end() || found->value.empty() ? nullptr : &found->value;
}

void Runtime::set_output(std::uint32_t node, std::string_view socket, Value value) {
    const auto& outputs = graph_.nodes[node].outputs;
    const auto found = std::ranges::find(outputs, socket, &NodeOutput::id);
    if (found != outputs.end()) { states_[node].outputs[static_cast<std::size_t>(found - outputs.begin())] = std::move(value); }
}

Value Runtime::input(std::uint32_t node, std::string_view id) {
    const auto& inputs = graph_.nodes[node].inputs;
    const auto found = std::ranges::find(inputs, id, &NodeInput::id);
    if (found == inputs.end()) { return Value{}; }
    if (const Literal* literal = std::get_if<Literal>(&found->source)) { return Value::from_literal(*literal, found->kind); }
    const Link& link = std::get<Link>(found->source);
    return output(link.node, link.socket);
}

Value Runtime::input_or(std::uint32_t node, std::string_view id, const Value& fallback) {
    const auto& inputs = graph_.nodes[node].inputs;
    return std::ranges::find(inputs, id, &NodeInput::id) == inputs.end() ? fallback : input(node, id);
}

const Value& Runtime::output(std::uint32_t node, std::string_view socket) {
    NodeState& state = states_[node];
    const bool on_demand = state.op == Op::Pure || state.op == Op::MathSwitch || state.op == Op::MathSelect
        || state.op == Op::QuatFromAngles || state.op == Op::InputGet || state.op == Op::SharedGet || state.op == Op::VariableGet || state.op == Op::PointerGet;
    if (on_demand && state.evaluated_at != epoch_) {
        evaluate(node);
        state.evaluated_at = epoch_;
    }
    const auto& outputs = graph_.nodes[node].outputs;
    const auto found = std::ranges::find(outputs, socket, &NodeOutput::id);
    // validation guarantees that the socket exists
    return state.outputs[static_cast<std::size_t>(found - outputs.begin())];
}

void Runtime::evaluate(std::uint32_t node) {
    NodeState& state = states_[node];
    const Declaration& declaration = graph_.declarations[graph_.nodes[node].declaration];
    switch (state.op) {
        case Op::Pure: {
            std::vector<Value> inputs;
            for (const OperationSocket& socket : declaration.operation->inputs()) { inputs.push_back(input(node, socket.id)); }
            std::vector<Value> outputs(declaration.operation->outputs().size());
            state.pure(inputs, outputs);
            for (std::size_t i = 0; i < outputs.size(); ++i) { state.outputs[i] = std::move(outputs[i]); }
            break;
        }
        case Op::MathSelect:
            state.outputs[0] = input(node, input(node, "condition").as_bool() ? "a" : "b");
            break;
        case Op::MathSwitch: {
            const std::int32_t selection = input(node, "selection").as_int();
            const bool listed = std::ranges::find(state.cases, selection) != state.cases.end();
            state.outputs[0] = input(node, listed ? std::to_string(selection) : std::string("default"));
            break;
        }
        case Op::QuatFromAngles: {
            // the half-angle quaternion of each axis, multiplied in the configured order
            static const PureFunction multiply = find_pure_function("math/quatMul");
            Value product = Value::default_of(TypeKind::Float4);
            for (std::size_t i = 0; i < 3; ++i) {
                const auto axis = static_cast<std::size_t>(state.list[i]);
                static constexpr std::string_view kAxes[] = {"x", "y", "z"};
                const double half = input(node, kAxes[axis]).as_float() / 2;
                Value turn;
                turn.kind = TypeKind::Float4;
                turn.n[axis] = std::sin(half);
                turn.n[3] = std::cos(half);
                if (i == 0) { product = turn; continue; }
                const Value in[2] = {product, turn};
                Value out[1];
                multiply(std::span<const Value>(in), std::span<Value>(out));
                product = out[0];
            }
            state.outputs[0] = std::move(product);
            break;
        }
        case Op::InputGet: {
            if (state.counter < 0) { break; }
            const auto action = static_cast<std::size_t>(state.counter);
            const InputState held = input_enabled(action) ? input_frame_[action] : InputState{};
            Value value;
            value.kind = TypeKind::Float2;
            value.n[0] = held.x;
            value.n[1] = held.y;
            set_output(node, "pressed", Value::of_bool(held.pressed));
            set_output(node, "value", value);
            break;
        }
        case Op::SharedGet: {
            if (state.counter < 0) { break; }
            const LinkData::Shared& entry = links_->shared[static_cast<std::size_t>(state.counter)];
            set_output(node, "value", shared_->at({entry.name, entry.kind}));
            break;
        }
        case Op::VariableGet:
            state.outputs[0] = variables_[static_cast<std::size_t>(state.counter)];
            break;
        case Op::PointerGet:
        {
            const TypeKind kind = graph_.nodes[node].outputs[0].kind;
            const auto pointer = resolve_pointer(node);
            auto value = pointer ? own_property(*pointer) : std::nullopt;
            if (pointer && !value && objects_ != nullptr) { value = objects_->get(*pointer); }
            const bool valid = value && value->kind == kind;
            state.outputs[0] = valid ? std::move(*value) : Value::default_of(kind);
            state.outputs[1] = Value::of_bool(valid);
            break;
        }
        default: break;
    }
}

bool Runtime::accepts_flow(std::uint32_t node, std::string_view socket) const {
    const NodeState& state = states_[node];
    switch (state.op) {
        case Op::Send: case Op::StopPropagation: case Op::Branch: case Op::CancelDelay: case Op::For: case Op::Sequence:
        case Op::Switch: case Op::While: case Op::Log: case Op::VariableSet: case Op::VariableInterpolate:
        case Op::PointerSet: case Op::PointerInterpolate: case Op::AnimationStart: case Op::AnimationStop: case Op::AnimationStopAt:
            return socket == "in";
        case Op::DoN: case Op::MultiGate: case Op::Throttle: return socket == "in" || socket == "reset";
        case Op::SetDelay: case Op::ShowLine: case Op::ShowChoices: return socket == "in" || socket == "cancel";
        case Op::ShowPrompt: return socket == "in" || socket == "hide";
        case Op::SceneLoad: case Op::SceneSwitch: case Op::SharedSet: return socket == "in";
        case Op::WaitAll: {
            if (socket == "reset") { return true; }
            for (std::int64_t i = 0; i < state.counter; ++i) { if (socket == std::to_string(i)) { return true; } }
            return false;
        }
        default: return false;
    }
}

void Runtime::fire(std::uint32_t node, std::string_view flow) {
    const auto& flows = graph_.nodes[node].flows;
    const auto found = std::ranges::find(flows, flow, &NodeFlow::id);
    // a flow to an input socket the target does not have is unconnected
    if (found == flows.end() || !accepts_flow(found->node, found->socket)) { return; }
    activate(found->node, found->socket);
}

void Runtime::queue_flow(std::uint32_t node, std::string_view flow) {
    const auto& flows = graph_.nodes[node].flows;
    const auto found = std::ranges::find(flows, flow, &NodeFlow::id);
    if (found == flows.end() || !accepts_flow(found->node, found->socket)) { return; }
    queue_.push_back({found->node, found->socket, {}, false});
}

void Runtime::cancel_delay(std::uint64_t id) {
    const auto found = delays_.find(id);
    if (found == delays_.end()) { return; }
    std::erase(states_[found->second.node].delays, id);
    delays_.erase(found);
}

std::string Runtime::format_log(std::uint32_t node, const std::string& message) {
    // the same state machine as parse_message_template, substituting as it goes
    std::string text;
    int state = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i < message.size(); ++i) {
        const char c = message[i];
        if (c == '{') {
            if (state == 0) { state = 1; } else { state = 0; text += '{'; }
        } else if (c == '}') {
            if (state == 0) { state = 3; }
            else if (state == 3) { state = 0; text += '}'; }
            else { text += format_value(input(node, std::string_view(message).substr(start + 1, i - start - 1))); state = 0; }
        } else if (state == 1) {
            start = i - 1;
            state = 2;
        } else if (state == 0) {
            text += c;
        }
    }
    return text;
}

void Runtime::activate(std::uint32_t node, std::string_view socket, std::span<const EventArgument> arguments) {
    NodeState& state = states_[node];
    const Node& source = graph_.nodes[node];
    // after a switch the graph no longer exists
    if (switched_to_ >= 0) { return; }
    // every activation sees fresh values from the pure nodes it reads
    ++epoch_;
    const double nan = std::numeric_limits<double>::quiet_NaN();

    switch (state.op) {
        case Op::OnStart: fire(node, "out"); break;

        case Op::OnTick:
            if (std::isnan(state.number)) {
                set_output(node, "timeSinceStart", Value::of_float(0));
                set_output(node, "timeSinceLastTick", Value::of_float(nan));
                state.number = time_;
            } else {
                set_output(node, "timeSinceStart", Value::of_float(time_ - state.number));
                set_output(node, "timeSinceLastTick", Value::of_float(time_ - state.last_call));
            }
            state.last_call = time_;
            fire(node, "out");
            break;

        case Op::ShowLine: {
            if (socket == "cancel") {
                if (line_ && line_->node == node) {
                    line_.reset();
                    if (ui_host != nullptr && ui_host->hide_line) { ui_host->hide_line(); }
                }
                break;
            }
            LineRequest request;
            request.text = input_or(node, "text", Value::of_int(-1)).as_int();
            request.speaker = input_or(node, "speaker", Value::of_int(-1)).as_int();
            const double duration = input(node, "duration").as_float();
            const bool speaker_known = request.speaker == -1
                || (ui_ != nullptr && request.speaker >= 0 && static_cast<std::size_t>(request.speaker) < ui_->speakers.size());
            if (ui_host == nullptr || !ui_host->show_line || !valid_string(request.text) || !speaker_known) { fire(node, "err"); break; }
            // NaN and non-positive durations mean until the player dismisses the line
            request.duration = duration > 0 ? duration : 0;
            // a line on show is replaced, and its `done` never follows
            line_ = UiRequest{node, request.duration > 0 ? time_ + request.duration : std::numeric_limits<double>::infinity()};
            ui_host->show_line(request);
            fire(node, "out");
            break;
        }

        case Op::ShowChoices: {
            if (socket == "cancel") {
                if (choices_ && choices_->node == node) {
                    choices_.reset();
                    if (ui_host != nullptr && ui_host->hide_choices) { ui_host->hide_choices(); }
                }
                break;
            }
            ChoicesRequest request;
            request.prompt = input_or(node, "prompt", Value::of_int(-1)).as_int();
            bool valid = request.prompt == -1 || valid_string(request.prompt), any = false;
            UiRequest asked{node, 0};
            for (int slot = 0; slot < 4; ++slot) {
                request.text[slot] = input_or(node, std::format("text{}", slot), Value::of_int(-1)).as_int();
                // an empty slot is never enabled, whatever its socket says
                request.enabled[slot] = request.text[slot] != -1 && input_or(node, std::format("enabled{}", slot), Value::of_bool(true)).as_bool();
                valid = valid && (request.text[slot] == -1 || valid_string(request.text[slot]));
                asked.pickable[slot] = request.enabled[slot];
                any = any || request.enabled[slot];
            }
            if (ui_host == nullptr || !ui_host->show_choices || !valid || !any) { fire(node, "err"); break; }
            const double timeout = input(node, "timeout").as_float();
            request.timeout = timeout > 0 ? timeout : 0;
            asked.deadline = request.timeout > 0 ? time_ + request.timeout : std::numeric_limits<double>::infinity();
            choices_ = asked;
            set_output(node, "choice", Value::of_int(-1));
            ui_host->show_choices(request);
            fire(node, "out");
            break;
        }

        case Op::SceneLoad: {
            const int asset = usable_asset(input_or(node, "asset", Value::of_int(-1)));
            if (asset < 0) { fire(node, "err"); break; }
            LoadState& loaded = asset_states_[static_cast<std::size_t>(asset)];
            if (loaded == LoadState::Loaded) { fire(node, "out"); queue_flow(node, "done"); break; }
            if (loaded == LoadState::Unloaded) {
                if (scene_host == nullptr || !scene_host->load_asset) { fire(node, "err"); break; }
                loaded = LoadState::Loading;
                load_waiters_.emplace_back(asset, node);
                // the host may answer from inside this call
                scene_host->load_asset(asset);
            } else {
                load_waiters_.emplace_back(asset, node);
            }
            fire(node, "out");
            break;
        }

        case Op::SceneSwitch: {
            // one switch at a time; a second request while one is under way is dropped
            if (pending_switch_ >= 0) { break; }
            const int asset = usable_asset(input_or(node, "asset", Value::of_int(-1)));
            if (asset < 0 || scene_host == nullptr || !scene_host->switch_asset) { fire(node, "err"); break; }
            LoadState& loaded = asset_states_[static_cast<std::size_t>(asset)];
            // a host that gives no load function prepares the asset as part of the switch
            if (loaded == LoadState::Loaded || !scene_host->load_asset) { switch_now(asset); break; }
            pending_switch_ = asset;
            switch_node_ = node;
            switch_ready_ = false;
            if (loaded == LoadState::Unloaded) {
                loaded = LoadState::Loading;
                scene_host->load_asset(asset);
            }
            break;
        }

        case Op::SharedSet: {
            if (state.counter < 0) { break; }
            const LinkData::Shared& entry = links_->shared[static_cast<std::size_t>(state.counter)];
            (*shared_)[{entry.name, entry.kind}] = input(node, "value");
            fire(node, "out");
            break;
        }

        case Op::ShowPrompt: {
            if (socket == "hide") {
                if (state.counter >= 0) {
                    if (ui_host != nullptr && ui_host->hide_prompt) { ui_host->hide_prompt(static_cast<int>(state.counter)); }
                    state.counter = -1;
                }
                break;
            }
            const Value target = input(node, "node");
            const int text = input_or(node, "text", Value::of_int(-1)).as_int(), action = input_or(node, "action", Value::of_int(-1)).as_int();
            // the ref must name a node of the scene
            constexpr std::string_view nodes = "/nodes/";
            std::int64_t scene_node = -1;
            if (target.pointer && target.pointer->starts_with(nodes) && objects_ != nullptr && objects_->get(*target.pointer)) {
                const std::string digits = target.pointer->substr(nodes.size());
                if (!digits.empty() && digits.size() <= 9 && std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) { scene_node = std::stol(digits); }
            }
            const bool action_known = action == -1 || (action >= 0 && static_cast<std::size_t>(action) < input_now_.size());
            if (ui_host == nullptr || !ui_host->show_prompt || scene_node < 0 || !valid_string(text) || !action_known) { fire(node, "err"); break; }
            // moving the prompt to another node takes it off the one it was on
            if (state.counter >= 0 && state.counter != scene_node && ui_host->hide_prompt) { ui_host->hide_prompt(static_cast<int>(state.counter)); }
            state.counter = scene_node;
            ui_host->show_prompt(static_cast<int>(scene_node), text, action);
            fire(node, "out");
            break;
        }

        case Op::InputPressed: case Op::InputReleased:
            // the values of this press or release came with the queued event
            for (const EventArgument& argument : arguments) { set_output(node, argument.id, argument.value); }
            fire(node, "out");
            break;

        case Op::Receive: {
            const Event& event = graph_.events[static_cast<std::size_t>(state.counter)];
            if (cancelled_events_.contains(event_ref(static_cast<std::size_t>(state.counter) + 2))) { break; }
            for (const EventValue& value : event.values) {
                const auto given = std::ranges::find(arguments, std::string_view(value.id), &EventArgument::id);
                set_output(node, value.id, given != arguments.end() ? given->value : Value::from_literal(value.initial, graph_.types[value.initial.type]));
            }
            fire(node, "out");
            break;
        }

        case Op::Send: {
            const auto index = static_cast<std::size_t>(state.counter);
            const Event& event = graph_.events[index];
            std::vector<EventArgument> values;
            for (const EventValue& value : event.values) { values.push_back({value.id, input(node, value.id)}); }
            // receivers run on the next tick, in node order
            for (std::uint32_t other = 0; other < states_.size(); ++other) {
                if (states_[other].op == Op::Receive && static_cast<std::size_t>(states_[other].counter) == index) {
                    queue_.push_back({other, {}, values, true});
                }
            }
            if (on_event && !event.id.empty()) { on_event(event, values); }
            fire(node, "out");
            break;
        }

        case Op::StopPropagation: {
            const Value event = input(node, "event");
            if (event.pointer) {
                (input(node, "stopImmediate").as_bool() ? cancelled_events_ : pending_cancelled_events_).insert(*event.pointer);
            }
            fire(node, "out");
            break;
        }

        case Op::Branch: fire(node, input(node, "condition").as_bool() ? "true" : "false"); break;

        case Op::Sequence:
            for (const std::string& flow : state.sorted_flows) { fire(node, flow); }
            break;

        case Op::Switch: {
            const std::int32_t selection = input(node, "selection").as_int();
            const bool listed = std::ranges::find(state.cases, selection) != state.cases.end();
            fire(node, listed ? std::to_string(selection) : std::string("default"));
            break;
        }

        case Op::For: {
            std::int64_t index = input(node, "startIndex").as_int();
            set_output(node, "index", Value::of_int(static_cast<std::int32_t>(index)));
            while (true) {
                ++epoch_;
                if (index >= input(node, "endIndex").as_int()) { break; }
                fire(node, "loopBody");
                ++index;
                set_output(node, "index", Value::of_int(wrap_int32(static_cast<double>(index))));
            }
            fire(node, "completed");
            break;
        }

        case Op::While:
            while (true) {
                ++epoch_;
                if (!input(node, "condition").as_bool()) { break; }
                fire(node, "loopBody");
            }
            fire(node, "completed");
            break;

        case Op::DoN:
            if (socket == "reset") {
                state.counter = 0;
                set_output(node, "currentCount", Value::of_int(0));
                break;
            }
            if (state.counter >= input(node, "n").as_int()) { break; }
            ++state.counter;
            set_output(node, "currentCount", Value::of_int(static_cast<std::int32_t>(state.counter)));
            fire(node, "out");
            break;

        case Op::MultiGate: {
            const auto refill = [&] {
                state.list.clear();
                for (std::size_t i = 0; i < source.flows.size(); ++i) { state.list.push_back(static_cast<std::int32_t>(i)); }
            };
            const auto pick = [&]() -> std::int64_t {
                return state.flag_a && !state.list.empty()
                    ? std::uniform_int_distribution<std::int64_t>(0, static_cast<std::int64_t>(state.list.size()) - 1)(random_engine()) : 0;
            };
            if (socket == "reset") {
                refill();
                state.counter = pick();
                set_output(node, "lastIndex", Value::of_int(-1));
                break;
            }
            if (state.list.empty()) { break; }
            const std::int32_t chosen = state.list[static_cast<std::size_t>(state.counter)];
            set_output(node, "lastIndex", Value::of_int(chosen));
            // remove before firing, so that a reset from inside the flow is not undone
            state.list.erase(state.list.begin() + state.counter);
            if (state.list.empty() && state.flag_b) { refill(); }
            state.counter = state.list.empty() ? 0 : (state.flag_a ? pick() : state.counter % static_cast<std::int64_t>(state.list.size()));
            fire(node, state.sorted_flows[static_cast<std::size_t>(chosen)]);
            break;
        }

        case Op::WaitAll: {
            if (socket == "reset") {
                state.list.clear();
                for (std::int32_t i = 0; i < state.counter; ++i) { state.list.push_back(i); }
                set_output(node, "remainingInputs", Value::of_int(static_cast<std::int32_t>(state.list.size())));
                break;
            }
            const std::int32_t which = std::atoi(std::string(socket).c_str());
            if (std::erase(state.list, which) > 0) {
                set_output(node, "remainingInputs", Value::of_int(static_cast<std::int32_t>(state.list.size())));
            }
            fire(node, state.list.empty() ? "completed" : "out");
            break;
        }

        case Op::SetDelay: {
            if (socket == "cancel") {
                set_output(node, "lastDelay", Value::of_ref(std::nullopt));
                for (const std::uint64_t id : std::vector<std::uint64_t>(state.delays)) { cancel_delay(id); }
                break;
            }
            const double duration = input(node, "duration").as_float();
            if (!std::isfinite(duration) || duration < 0 || duration * 1000 > 2147483647.0) { fire(node, "err"); break; }
            const std::uint64_t id = next_delay_++;
            delays_[id] = {time_ + duration, node};
            state.delays.push_back(id);
            set_output(node, "lastDelay", Value::of_ref(delay_ref(id)));
            fire(node, "out");
            break;
        }

        case Op::CancelDelay: {
            const Value delay = input(node, "delay");
            const std::string prefix = "/extensions/KHR_interactivity/delays/";
            if (delay.pointer && delay.pointer->starts_with(prefix)) {
                const std::string digits = delay.pointer->substr(prefix.size());
                if (!digits.empty() && std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) { cancel_delay(std::stoull(digits)); }
            }
            fire(node, "out");
            break;
        }

        case Op::Throttle: {
            if (socket == "reset") {
                state.number = nan;
                set_output(node, "lastRemainingTime", Value::of_float(nan));
                break;
            }
            const double duration = input(node, "duration").as_float();
            if (!std::isfinite(duration) || duration < 0) { fire(node, "err"); break; }
            if (!std::isnan(state.number)) {
                const double elapsed = time_ - state.last_call;
                if (elapsed < duration) {
                    state.number = duration - elapsed;
                    set_output(node, "lastRemainingTime", Value::of_float(state.number));
                    break;
                }
            }
            state.number = 0;
            set_output(node, "lastRemainingTime", Value::of_float(0));
            state.last_call = time_;
            fire(node, "out");
            break;
        }

        case Op::Log: {
            const auto* message = configuration(node, "message");
            const auto* severity = configuration(node, "severity");
            const std::string* text = message != nullptr ? std::get_if<std::string>(&message->front()) : nullptr;
            const double* level = severity != nullptr ? std::get_if<double>(&severity->front()) : nullptr;
            // an invalid template or severity falls back to the default configuration: an empty message
            const bool valid = (message == nullptr || (text != nullptr && parse_message_template(*text)))
                && (severity == nullptr || (level != nullptr && *level == std::floor(*level)));
            if (on_log) { on_log(valid && level != nullptr ? static_cast<int>(*level) : 0, valid && text != nullptr ? format_log(node, *text) : std::string()); }
            fire(node, "out");
            break;
        }

        case Op::VariableSet: {
            // read every value before writing any, so that a swap works
            std::vector<Value> values;
            for (const std::int32_t variable : state.list) { values.push_back(input(node, std::to_string(variable))); }
            for (std::size_t i = 0; i < state.list.size(); ++i) {
                interpolations_.erase(static_cast<std::uint32_t>(state.list[i]));
                variables_[static_cast<std::size_t>(state.list[i])] = std::move(values[i]);
            }
            fire(node, "out");
            break;
        }

        case Op::VariableInterpolate: {
            const auto variable = static_cast<std::uint32_t>(state.counter);
            const Value target = input(node, "value"), p1 = input(node, "p1"), p2 = input(node, "p2");
            const double duration = input(node, "duration").as_float();
            const bool valid = std::isfinite(duration) && duration >= 0 && std::isfinite(p1.n[0]) && std::isfinite(p1.n[1])
                && std::isfinite(p2.n[0]) && std::isfinite(p2.n[1]) && p1.n[0] >= 0 && p1.n[0] <= 1 && p2.n[0] >= 0 && p2.n[0] <= 1;
            if (!valid) { fire(node, "err"); break; }
            interpolations_[variable] = {node, variables_[variable], target, time_, duration, {p1.n[0], p1.n[1]}, {p2.n[0], p2.n[1]},
                                         state.flag_a && target.kind == TypeKind::Float4};
            fire(node, "out");
            break;
        }

        case Op::PointerSet: {
            const Value value = input(node, "value");
            // shared values are the runtime's own and need no object model
            if (const auto own = resolve_pointer(node); own && shared_of(*own) != nullptr) {
                const LinkData::Shared& entry = *shared_of(*own);
                if (entry.kind != value.kind) { fire(node, "err"); break; }
                (*shared_)[{entry.name, entry.kind}] = value;
                fire(node, "out");
                break;
            }
            const auto pointer = objects_ != nullptr ? resolve_pointer(node) : std::nullopt;
            if (!pointer || !objects_->set(*pointer, value)) { fire(node, "err"); break; }
            pointer_interpolations_.erase(*pointer);
            fire(node, "out");
            break;
        }

        case Op::PointerInterpolate: {
            const Value target = input(node, "value"), p1 = input(node, "p1"), p2 = input(node, "p2");
            const double duration = input(node, "duration").as_float();
            const bool valid = std::isfinite(duration) && duration >= 0 && std::isfinite(p1.n[0]) && std::isfinite(p1.n[1])
                && std::isfinite(p2.n[0]) && std::isfinite(p2.n[1]) && p1.n[0] >= 0 && p1.n[0] <= 1 && p2.n[0] >= 0 && p2.n[0] <= 1;
            const auto pointer = valid && objects_ != nullptr ? resolve_pointer(node) : std::nullopt;
            const auto current = pointer ? objects_->get(*pointer) : std::nullopt;
            // writing the current value back tells whether the property can be written at all
            if (!current || current->kind != target.kind || !objects_->set(*pointer, *current)) { fire(node, "err"); break; }
            pointer_interpolations_.insert_or_assign(*pointer, Interpolation{node, *current, target, time_, duration, {p1.n[0], p1.n[1]},
                                                                             {p2.n[0], p2.n[1]}, pointer->ends_with("/rotation")});
            fire(node, "out");
            break;
        }

        case Op::AnimationStart: {
            const auto animation = animation_of(input(node, "animation"));
            const double start = input(node, "startTime").as_float(), end = input(node, "endTime").as_float();
            const double speed = input(node, "speed").as_float();
            // the end may be infinite, for playback that never finishes by itself
            if (!animation || !std::isfinite(start) || std::isnan(end) || !std::isfinite(speed) || speed <= 0) { fire(node, "err"); break; }
            Playback& playback = playbacks_[*animation];
            playback.playing = playback.active = true;
            playback.start = start;
            playback.end = playback.stop = end;
            playback.speed = speed;
            playback.started_at = time_;
            playback.end_node = node;
            playback.stop_node.reset();
            playback.virtual_playhead = start;
            apply_animation(*animation, start);
            fire(node, "out");
            break;
        }

        case Op::AnimationStop: {
            const auto animation = animation_of(input(node, "animation"));
            if (!animation) { fire(node, "err"); break; }
            Playback& playback = playbacks_[*animation];
            // it rests where it is now, and nobody's `done` follows
            const double now = animation_time(playback);
            playback.playing = playback.active = false;
            playback.end_node.reset();
            playback.stop_node.reset();
            playback.virtual_playhead = now;
            apply_animation(*animation, now);
            fire(node, "out");
            break;
        }

        case Op::AnimationStopAt: {
            const auto animation = animation_of(input(node, "animation"));
            const double stop = input(node, "stopTime").as_float();
            if (!animation || std::isnan(stop)) { fire(node, "err"); break; }
            Playback& playback = playbacks_[*animation];
            if (playback.active) {
                playback.stop = stop;
                playback.stop_node = node;
            }
            fire(node, "out");
            break;
        }

        default: break;
    }
}

bool Runtime::send_event(std::string_view id, std::span<const EventArgument> arguments) {
    if (id.empty()) { return false; }
    const auto found = std::ranges::find(graph_.events, id, &Event::id);
    if (found == graph_.events.end()) { return false; }
    const auto index = static_cast<std::size_t>(found - graph_.events.begin());
    // keep only values the event declares, under the event's own ids, which outlive the caller's strings
    std::vector<EventArgument> values;
    for (const EventValue& value : found->values) {
        const auto given = std::ranges::find(arguments, std::string_view(value.id), &EventArgument::id);
        if (given != arguments.end() && given->value.kind == graph_.types[value.initial.type]) { values.push_back({value.id, given->value}); }
    }
    for (std::uint32_t node = 0; node < states_.size(); ++node) {
        if (states_[node].op == Op::Receive && static_cast<std::size_t>(states_[node].counter) == index) {
            queue_.push_back({node, {}, values, true});
        }
    }
    return true;
}

bool Runtime::dismiss_line() {
    if (!line_) { return false; }
    const std::uint32_t node = line_->node;
    line_.reset();
    queue_flow(node, "done");
    return true;
}

bool Runtime::choose(int option) {
    if (!choices_ || option < 0 || option >= 4 || !choices_->pickable[option]) { return false; }
    const std::uint32_t node = choices_->node;
    choices_.reset();
    set_output(node, "choice", Value::of_int(option));
    queue_flow(node, "chosen");
    return true;
}

void Runtime::advance_ui() {
    if (line_ && time_ >= line_->deadline) {
        const std::uint32_t node = line_->node;
        line_.reset();
        if (ui_host != nullptr && ui_host->hide_line) { ui_host->hide_line(); }
        queue_flow(node, "done");
    }
    if (choices_ && time_ >= choices_->deadline) {
        const std::uint32_t node = choices_->node;
        choices_.reset();
        set_output(node, "choice", Value::of_int(-1));
        if (ui_host != nullptr && ui_host->hide_choices) { ui_host->hide_choices(); }
        queue_flow(node, "timeout");
    }
}

int Runtime::usable_asset(const Value& index) const {
    const int asset = index.as_int();
    if (links_ == nullptr || asset < 0 || static_cast<std::size_t>(asset) >= links_->assets.size()) { return -1; }
    return links_->assets[static_cast<std::size_t>(asset)].usable ? asset : -1;
}

bool Runtime::asset_loaded(int asset, bool success) {
    if (asset < 0 || static_cast<std::size_t>(asset) >= asset_states_.size()) { return false; }
    asset_states_[static_cast<std::size_t>(asset)] = success ? LoadState::Loaded : LoadState::Unloaded;
    if (switched_to_ >= 0) { return true; }
    std::erase_if(load_waiters_, [&](const std::pair<int, std::uint32_t>& waiter) {
        if (waiter.first != asset) { return false; }
        queue_flow(waiter.second, success ? "done" : "err");
        return true;
    });
    if (pending_switch_ == asset) {
        if (success) {
            // the switch itself happens at the start of the next tick, where the host expects to be called
            switch_ready_ = true;
        } else {
            pending_switch_ = -1;
            queue_flow(switch_node_, "err");
        }
    }
    return true;
}

void Runtime::switch_now(int asset) {
    switched_to_ = asset;
    pending_switch_ = -1;
    // nothing of this graph runs again
    queue_.clear();
    delays_.clear();
    interpolations_.clear();
    pointer_interpolations_.clear();
    load_waiters_.clear();
    for (Playback& playback : playbacks_) { playback = Playback{}; }
    if (line_) { line_.reset(); if (ui_host != nullptr && ui_host->hide_line) { ui_host->hide_line(); } }
    if (choices_) { choices_.reset(); if (ui_host != nullptr && ui_host->hide_choices) { ui_host->hide_choices(); } }
    scene_host->switch_asset(asset);
}

void Runtime::advance_scene() {
    if (pending_switch_ >= 0 && switch_ready_ && scene_host != nullptr && scene_host->switch_asset) { switch_now(pending_switch_); }
}

const Value* Runtime::shared_value(std::string_view name) const {
    if (links_ == nullptr) { return nullptr; }
    for (const LinkData::Shared& entry : links_->shared) {
        if (entry.kind != TypeKind::Custom && entry.name == name) { return &shared_->at({entry.name, entry.kind}); }
    }
    return nullptr;
}

bool Runtime::set_shared_value(std::string_view name, const Value& value) {
    if (links_ == nullptr) { return false; }
    for (const LinkData::Shared& entry : links_->shared) {
        if (entry.kind == value.kind && entry.name == name) { (*shared_)[{entry.name, entry.kind}] = value; return true; }
    }
    return false;
}

bool Runtime::input_enabled(std::size_t action) const {
    const auto enabled = objects_ != nullptr ? objects_->get(std::format("/extensions/NRG_interactivity_input/actions/{}/enabled", action)) : std::nullopt;
    return enabled && enabled->as_bool();
}

void Runtime::set_input(std::size_t action, int controller, bool pressed, double x, double y) {
    if (action >= input_now_.size()) { return; }
    InputState& state = input_now_[action];
    const bool changed = state.pressed != pressed;
    const double held_for = time_ - state.since;
    state.x = x;
    state.y = y;
    state.pressed = pressed;
    if (!changed) { return; }
    if (pressed) { state.since = time_; }
    // a disabled action still tracks what is held, but tells the graph nothing
    if (!input_enabled(action)) { return; }
    const Op wanted = pressed ? Op::InputPressed : Op::InputReleased;
    for (std::uint32_t node = 0; node < states_.size(); ++node) {
        if (states_[node].op != wanted || states_[node].counter != static_cast<std::int64_t>(action)) { continue; }
        std::vector<EventArgument> values = {{"controllerIndex", Value::of_int(controller)}};
        if (!pressed) { values.push_back({"duration", Value::of_float(held_for)}); }
        queue_.push_back({node, {}, std::move(values), true});
    }
}

std::optional<std::size_t> Runtime::animation_of(const Value& ref) const {
    // a ref stands for the index it ends with
    if (!ref.pointer) { return std::nullopt; }
    const std::size_t slash = ref.pointer->rfind('/');
    if (slash == std::string::npos) { return std::nullopt; }
    const std::string_view digits = std::string_view(*ref.pointer).substr(slash + 1);
    if (digits.empty() || digits.size() > 9 || !std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) { return std::nullopt; }
    const std::size_t index = std::stoul(std::string(digits));
    return index < animations_.size() ? std::optional<std::size_t>(index) : std::nullopt;
}

double Runtime::animation_time(const Playback& playback) const {
    if (!playback.active) { return playback.virtual_playhead; }
    const double direction = playback.start <= playback.end ? 1.0 : -1.0;
    return playback.start + direction * std::max(0.0, time_ - playback.started_at) * playback.speed;
}

void Runtime::apply_animation(std::size_t index, double requested) {
    const Animation& animation = animations_[index];
    // the requested time wraps into one pass of the animation, so that it loops
    double time = 0;
    if (std::isfinite(animation.max_time) && animation.max_time != 0) {
        const double max = animation.max_time;
        const double iteration = requested > 0 ? std::ceil((requested - max) / max) : std::floor(requested / max);
        time = requested - iteration * max;
    }
    playbacks_[index].playhead = time;
    if (objects_ == nullptr) { return; }
    static constexpr std::string_view kNames[] = {"translation", "rotation", "scale"};
    for (const AnimationChannel& channel : animation.channels) {
        Value value;
        value.kind = channel.path == AnimationChannel::Path::Rotation ? TypeKind::Float4 : TypeKind::Float3;
        channel.sample(time, value.n.data());
        objects_->set(std::format("/nodes/{}/{}", channel.node, kNames[static_cast<std::size_t>(channel.path)]), value);
    }
}

void Runtime::advance_animations() {
    for (std::size_t index = 0; index < playbacks_.size(); ++index) {
        Playback& playback = playbacks_[index];
        if (!playback.active) { continue; }
        const double now = animation_time(playback);
        // a stop time only counts inside the span being played; otherwise playback runs to its end
        const bool forward = playback.start < playback.end;
        const bool stops = playback.stop_node && (forward ? playback.stop >= playback.start && playback.stop < playback.end
            : playback.start > playback.end && playback.stop <= playback.start && playback.stop > playback.end);
        const double finish = stops ? playback.stop : playback.end;
        // a span of no length is over at once
        const bool reached = std::isfinite(finish) && (playback.start == playback.end || (forward ? now >= finish : now <= finish));
        if (!reached) {
            playback.virtual_playhead = now;
            apply_animation(index, now);
            continue;
        }
        const auto done = stops ? playback.stop_node : playback.end_node;
        playback.playing = playback.active = false;
        playback.end_node.reset();
        playback.stop_node.reset();
        playback.virtual_playhead = finish;
        apply_animation(index, finish);
        if (done) { queue_flow(*done, "done"); }
    }
}

const LinkData::Shared* Runtime::shared_of(std::string_view pointer) const {
    constexpr std::string_view prefix = "/extensions/NRG_interactivity_scene/shared/", suffix = "/value";
    if (links_ == nullptr || !pointer.starts_with(prefix) || !pointer.ends_with(suffix) || pointer.size() <= prefix.size() + suffix.size()) { return nullptr; }
    const std::string_view digits = pointer.substr(prefix.size(), pointer.size() - prefix.size() - suffix.size());
    std::size_t index = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), index);
    if (error != std::errc() || end != digits.data() + digits.size() || index >= links_->shared.size()) { return nullptr; }
    return links_->shared[index].kind != TypeKind::Custom ? &links_->shared[index] : nullptr;
}

std::optional<Value> Runtime::own_property(std::string_view pointer) const {
    if (const LinkData::Shared* entry = shared_of(pointer)) { return shared_->at({entry->name, entry->kind}); }
    if (pointer == "/extensions/NRG_interactivity_scene/shared.length" && links_ != nullptr) {
        return Value::of_int(static_cast<std::int32_t>(links_->shared.size()));
    }
    constexpr std::string_view ui_prefix = "/extensions/NRG_interactivity_ui/";
    if (pointer.starts_with(ui_prefix) && ui_ != nullptr) {
        const std::string_view name = pointer.substr(ui_prefix.size());
        if (name == "locale") { return Value::of_int(locale); }
        if (name == "lineActive") { return Value::of_bool(line_.has_value()); }
        if (name == "choicesActive") { return Value::of_bool(choices_.has_value()); }
        return std::nullopt;
    }
    constexpr std::string_view scene_prefix = "/extensions/NRG_interactivity_scene/assets";
    if (pointer.starts_with(scene_prefix) && links_ != nullptr) {
        const std::string_view rest = pointer.substr(scene_prefix.size());
        if (rest == ".length") { return Value::of_int(static_cast<std::int32_t>(asset_states_.size())); }
        constexpr std::string_view loaded = "/loaded";
        if (rest.size() > loaded.size() + 1 && rest.front() == '/' && rest.ends_with(loaded)) {
            const std::string_view digits = rest.substr(1, rest.size() - loaded.size() - 1);
            std::size_t index = 0;
            const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), index);
            if (error == std::errc() && end == digits.data() + digits.size() && index < asset_states_.size()) {
                return Value::of_bool(asset_states_[index] == LoadState::Loaded);
            }
        }
        return std::nullopt;
    }
    constexpr std::string_view animations = "/animations/";
    if (pointer.starts_with(animations)) {
        const std::string_view rest = pointer.substr(animations.size());
        const std::size_t slash = rest.find('/');
        const std::string_view digits = rest.substr(0, slash);
        if (digits.empty() || digits.size() > 9 || (digits.size() > 1 && digits[0] == '0')
            || !std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) {
            return std::nullopt;
        }
        const std::size_t index = std::stoul(std::string(digits));
        if (index >= animations_.size()) { return std::nullopt; }
        if (slash == std::string_view::npos) { return Value::of_ref(std::string(pointer)); }
        constexpr std::string_view state = "/extensions/KHR_interactivity/";
        const std::string_view name = rest.substr(slash);
        if (!name.starts_with(state)) { return std::nullopt; }
        const std::string_view property = name.substr(state.size());
        const Playback& playback = playbacks_[index];
        if (property == "isPlaying") { return Value::of_bool(playback.playing); }
        if (property == "playhead") { return Value::of_float(playback.playhead); }
        if (property == "virtualPlayhead") { return Value::of_float(playback.virtual_playhead); }
        if (property == "minTime") { return Value::of_float(animations_[index].min_time); }
        if (property == "maxTime") { return Value::of_float(animations_[index].max_time); }
        return std::nullopt;
    }

    // events and pending delays are objects of the graph itself; each reads as a ref to itself
    constexpr std::string_view events = "/extensions/KHR_interactivity/events/", delays = "/extensions/KHR_interactivity/delays/";
    const bool is_event = pointer.starts_with(events);
    if (!is_event && !pointer.starts_with(delays)) { return std::nullopt; }
    const std::string_view digits = pointer.substr(is_event ? events.size() : delays.size());
    if (digits.empty() || digits.size() > 18 || (digits.size() > 1 && digits[0] == '0')
        || !std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    const std::uint64_t index = std::stoull(std::string(digits));
    // the custom events are followed by onStart and onTick
    const bool exists = is_event ? index < graph_.events.size() + 2 : delays_.contains(index);
    return exists ? std::optional<Value>(Value::of_ref(std::string(pointer))) : std::nullopt;
}

std::optional<std::string> Runtime::resolve_pointer(std::uint32_t node) {
    const auto* configured = configuration(node, "pointer");
    const std::string* text = configured != nullptr ? std::get_if<std::string>(&configured->front()) : nullptr;
    if (text == nullptr) { return std::nullopt; }
    const std::string_view source = *text;
    if (source.empty()) { return std::string(); }
    std::string path;
    std::size_t begin = 1;
    while (true) {
        const std::size_t end = source.find('/', begin);
        const std::string_view segment = source.substr(begin, end == std::string_view::npos ? end : end - begin);
        const bool is_index = segment.size() >= 2 && segment[0] == '[' && segment[1] != '[';
        const bool is_ref = segment.size() >= 2 && segment[0] == '{' && segment[1] != '{';
        path += '/';
        if (is_index || is_ref) {
            // the id is a JSON pointer token: "~1" is "/" and "~0" is "~"
            std::string id;
            const std::string_view encoded = segment.substr(1, segment.size() - 2);
            for (std::size_t i = 0; i < encoded.size(); ++i) {
                if (encoded[i] == '~' && i + 1 < encoded.size()) { id += encoded[++i] == '1' ? '/' : '~'; } else { id += encoded[i]; }
            }
            const Value value = input(node, id);
            if (is_index) {
                if (value.as_int() < 0) { return std::nullopt; }
                path += std::to_string(value.as_int());
            } else {
                // a ref stands for the index it ends with
                if (!value.pointer) { return std::nullopt; }
                const std::size_t slash = value.pointer->rfind('/');
                const std::string_view digits = slash == std::string::npos ? std::string_view() : std::string_view(*value.pointer).substr(slash + 1);
                if (digits.empty() || !std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) { return std::nullopt; }
                path += digits;
            }
        } else {
            // doubled brackets are literal single ones
            for (std::size_t i = 0; i < segment.size(); ++i) {
                path += segment[i];
                if ((segment[i] == '[' || segment[i] == ']' || segment[i] == '{' || segment[i] == '}') && i + 1 < segment.size() && segment[i + 1] == segment[i]) { ++i; }
            }
        }
        if (end == std::string_view::npos) { break; }
        begin = end + 1;
    }
    return path;
}

void Runtime::tick(double delta_seconds) {
    if (switched_to_ >= 0) { return; }
    advance_scene();
    if (switched_to_ >= 0) { return; }
    if (!started_) {
        started_ = true;
        for (std::uint32_t index = 0; index < states_.size(); ++index) {
            if (states_[index].op == Op::OnStart) { queue_.push_back({index, {}, {}, true}); }
        }
    } else if (delta_seconds > 0) {
        time_ += delta_seconds;
    }

    // delays that ran out since the last tick continue in this one, earliest first
    std::vector<std::pair<double, std::uint64_t>> due;
    for (const auto& [id, delay] : delays_) { if (delay.due <= time_) { due.emplace_back(delay.due, id); } }
    std::ranges::sort(due);
    for (const auto& [when, id] : due) {
        const std::uint32_t node = delays_[id].node;
        cancel_delay(id);
        queue_flow(node, "done");
    }

    advance_ui();

    // input/get reads one state for the whole tick
    input_frame_ = input_now_;

    advance_animations();

    cancelled_events_.clear();
    pending_cancelled_events_.clear();

    // flows queued while these run wait for the next tick
    std::vector<QueuedFlow> queue;
    queue.swap(queue_);
    for (const QueuedFlow& item : queue) { activate(item.node, item.socket, item.arguments); }
    if (switched_to_ >= 0) { return; }

    // the value of an interpolation now, and whether it has reached its end
    const auto step = [&](const Interpolation& job, Value& value) {
        const double elapsed = time_ - job.start;
        if (elapsed >= job.duration) { value = job.to; return true; }
        const double q = cubic_bezier_ease(std::min(elapsed / job.duration, 1.0), job.p1, job.p2);
        if (job.slerp) {
            value = slerp_quaternion(job.from, job.to, q);
        } else {
            value = job.from;
            for (std::size_t i = 0; i < component_count(value.kind); ++i) { value.n[i] = job.from.n[i] + (job.to.n[i] - job.from.n[i]) * q; }
        }
        return false;
    };
    for (auto it = interpolations_.begin(); it != interpolations_.end();) {
        if (step(it->second, variables_[it->first])) {
            queue_flow(it->second.node, "done");
            it = interpolations_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = pointer_interpolations_.begin(); it != pointer_interpolations_.end();) {
        Value value;
        const bool finished = step(it->second, value);
        objects_->set(it->first, value);
        if (finished) {
            queue_flow(it->second.node, "done");
            it = pointer_interpolations_.erase(it);
        } else {
            ++it;
        }
    }

    for (const std::uint32_t node : tick_nodes_) { activate(node, {}); }
}

}  // namespace nrgltf
