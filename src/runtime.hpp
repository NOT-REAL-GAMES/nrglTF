// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "animation.hpp"
#include "graph.hpp"
#include "math_ops.hpp"
#include "scene.hpp"
#include "value.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace nrgltf {

/** One value carried by a custom event. */
struct EventArgument {
    std::string_view id;
    Value value;
};

/**
 * Runs one graph. Time only advances through tick(), so a host decides the pace and a test can
 * run a minute of graph time in an instant. The graph must outlive the runtime.
 */
class Runtime {
public:
    /** `objects` may be null, in which case no pointer resolves; it must outlive the runtime. */
    explicit Runtime(const Graph& graph, ObjectModel* objects = nullptr, std::span<const Animation> animations = {});

    /**
     * Advances time by `delta_seconds` and runs one tick: queued flows (the first tick starts with
     * event/onStart), then interpolations, then event/onTick.
     */
    void tick(double delta_seconds);

    /** Called when the graph sends a custom event that has an id. */
    std::function<void(const Event& event, std::span<const EventArgument> arguments)> on_event;
    /** Called by debug/log with the formatted message. */
    std::function<void(int severity, std::string_view message)> on_log;

    /**
     * Delivers a custom event from the host: every event/receive node of that event runs on the
     * next tick. Values that are left out, or whose type differs, take the event's defaults.
     * Returns false when the graph declares no event with this id.
     */
    bool send_event(std::string_view id, std::span<const EventArgument> arguments);

    /**
     * Reports the state of an input action of NRG_interactivity_input. A change of `pressed`
     * runs the action's pressed or released event nodes on the next tick; input/get sees the new
     * state from the next tick on. Out-of-range actions are ignored.
     */
    void set_input(std::size_t action, int controller, bool pressed, double x, double y);

    const std::vector<Value>& variables() const { return variables_; }
    double time() const { return time_; }

private:
    enum class Op : std::uint8_t {
        NoOp, Pure, MathSwitch, MathSelect, QuatFromAngles, VariableGet, PointerGet,
        OnStart, OnTick, Receive, Send, StopPropagation,
        Branch, CancelDelay, DoN, For, MultiGate, Sequence, SetDelay, Switch, Throttle, WaitAll, While,
        Log, VariableSet, VariableInterpolate, PointerSet, PointerInterpolate, AnimationStart, AnimationStop, AnimationStopAt,
        InputPressed, InputReleased, InputGet,
    };

    struct NodeState {
        Op op = Op::NoOp;
        PureFunction pure = nullptr;
        /** The current value of each output socket, in the order of Node::outputs. */
        std::vector<Value> outputs;
        std::uint64_t evaluated_at = 0;
        // per-operation state
        std::int64_t counter = 0;
        double number = 0;
        double last_call = 0;
        bool flag_a = false, flag_b = false;
        std::vector<std::int32_t> list;
        std::vector<std::int32_t> cases;
        std::vector<std::string> sorted_flows;
        std::vector<std::uint64_t> delays;
    };

    struct QueuedFlow {
        std::uint32_t node;
        std::string socket;
        /** For event/receive: the values the event carries. */
        std::vector<EventArgument> arguments;
        bool is_event = false;
    };

    struct Delay {
        double due;
        std::uint32_t node;
    };

    struct Interpolation {
        std::uint32_t node;
        Value from, to;
        double start, duration;
        double p1[2], p2[2];
        bool slerp;
    };

    /** The state of one animation; `active` while animation/start is playing it. */
    struct Playback {
        bool playing = false;
        double playhead = 0, virtual_playhead = 0;
        bool active = false;
        double start = 0, end = 0, stop = 0, speed = 1, started_at = 0;
        /** The animation/start node whose `done` follows the end, and the animation/stopAt node, if any. */
        std::optional<std::uint32_t> end_node, stop_node;
    };

    struct InputState {
        bool pressed = false;
        double x = 0, y = 0;
        /** When the action was last pressed, in graph time. */
        double since = 0;
    };

    bool input_enabled(std::size_t action) const;

    /** The index of the animation a ref names, or nullopt. */
    std::optional<std::size_t> animation_of(const Value& ref) const;
    double animation_time(const Playback& playback) const;
    /** Poses the animation's nodes at the requested time and moves its playhead there. */
    void apply_animation(std::size_t index, double requested);
    void advance_animations();

    const Value* find_input(std::uint32_t node, std::string_view id);
    Value input(std::uint32_t node, std::string_view id);
    const Value& output(std::uint32_t node, std::string_view socket);
    void evaluate(std::uint32_t node);
    void set_output(std::uint32_t node, std::string_view socket, Value value);
    const std::vector<ConfigurationItem>* configuration(std::uint32_t node, std::string_view id) const;

    bool accepts_flow(std::uint32_t node, std::string_view socket) const;
    void fire(std::uint32_t node, std::string_view flow);
    void queue_flow(std::uint32_t node, std::string_view flow);
    void activate(std::uint32_t node, std::string_view socket, std::span<const EventArgument> arguments = {});
    void cancel_delay(std::uint64_t id);
    /** The node's pointer with its template parameters filled in, or nullopt when one is unusable. */
    std::optional<std::string> resolve_pointer(std::uint32_t node);
    /** A property the runtime itself holds (an event or a pending delay), or nullopt. */
    std::optional<Value> own_property(std::string_view pointer) const;
    std::string format_log(std::uint32_t node, const std::string& message);

    const Graph& graph_;
    ObjectModel* objects_;
    std::span<const Animation> animations_;
    std::vector<Playback> playbacks_;
    /** The state the host last reported, and the copy of it that this tick's input/get nodes read. */
    std::vector<InputState> input_now_, input_frame_;
    std::map<std::string, Interpolation, std::less<>> pointer_interpolations_;
    std::vector<NodeState> states_;
    std::vector<Value> variables_;
    std::vector<QueuedFlow> queue_;
    std::map<std::uint64_t, Delay> delays_;
    std::uint64_t next_delay_ = 0;
    std::map<std::uint32_t, Interpolation> interpolations_;
    std::set<std::string> cancelled_events_, pending_cancelled_events_;
    std::vector<std::uint32_t> tick_nodes_;
    std::uint64_t epoch_ = 1;
    double time_ = 0;
    bool started_ = false;
    Value scratch_;
};

}  // namespace nrgltf
