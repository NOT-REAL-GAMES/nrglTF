// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "animation.hpp"
#include "extensions.hpp"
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

/** A line of text for the host to present (ui/showLine). */
struct LineRequest {
    int text = -1;
    /** Speaker index, or -1. */
    int speaker = -1;
    /** Seconds to show it; 0 means until the player dismisses it. */
    double duration = 0;
};

/** A question for the player (ui/showChoices). */
struct ChoicesRequest {
    /** String index of the question, or -1. */
    int prompt = -1;
    /** String index of each option, or -1 where the slot is empty. */
    int text[4] = {-1, -1, -1, -1};
    bool enabled[4] = {false, false, false, false};
    /** Seconds allowed; 0 means no limit. */
    double timeout = 0;
};

/**
 * How the runtime asks its host to present interface elements. The runtime keeps the time
 * limits itself and calls the hide function when an element goes away for any reason other than
 * the host's own dismiss_line or choose. Without a host, the operations take their `err` flow.
 */
struct UiHost {
    std::function<void(const LineRequest&)> show_line;
    std::function<void()> hide_line;
    std::function<void(const ChoicesRequest&)> show_choices;
    std::function<void()> hide_choices;
    std::function<void(int node, int text, int action)> show_prompt;
    std::function<void(int node)> hide_prompt;
};

/** What a host does for NRG_interactivity_scene. A function left empty means the host cannot do that. */
struct SceneHost {
    /** Start preparing a linked asset; answer later, or at once, with Runtime::asset_loaded. */
    std::function<void(int asset)> load_asset;
    /** The graph has ended and the linked asset is to take its place. */
    std::function<void(int asset)> switch_asset;
};

/**
 * Runs one graph. Time only advances through tick(), so a host decides the pace and a test can
 * run a minute of graph time in an instant. The graph must outlive the runtime.
 */
class Runtime {
public:
    /** `objects` may be null, in which case no pointer resolves; it must outlive the runtime. */
    explicit Runtime(const Graph& graph, ObjectModel* objects = nullptr, std::span<const Animation> animations = {},
                     const UiData* ui = nullptr, const LinkData* links = nullptr, SharedValues* shared = nullptr);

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

    /** The host that presents lines, choices and prompts; null when there is none. Not owned. */
    const UiHost* ui_host = nullptr;
    /** The player dismissed the line on show. Its `done` flow runs on the next tick. False when no line is on show. */
    bool dismiss_line();
    /** The player picked an option. Its `chosen` flow runs on the next tick. False when that slot cannot be picked now. */
    bool choose(int option);
    /** The host that loads and switches to linked assets; null when there is none. Not owned. */
    const SceneHost* scene_host = nullptr;
    /**
     * The host finished, or failed, preparing a linked asset. Nodes waiting for it continue on
     * the next tick. A host may also report an asset it prepared unasked. False when out of range.
     */
    bool asset_loaded(int asset, bool success);
    /** The linked asset the graph has switched to, or -1. Once set, the graph has ended and ticks do nothing. */
    int switched_to() const { return switched_to_; }
    /** The declared shared value of that name, or null. */
    const Value* shared_value(std::string_view name) const;
    /** Writes a declared shared value; false when no value of that name and type is declared. */
    bool set_shared_value(std::string_view name, const Value& value);

    /** The index of the locale in use, which a graph reads as /extensions/NRG_interactivity_ui/locale. */
    int locale = 0;

    const std::vector<Value>& variables() const { return variables_; }
    double time() const { return time_; }

private:
    enum class Op : std::uint8_t {
        NoOp, Pure, MathSwitch, MathSelect, QuatFromAngles, VariableGet, PointerGet,
        OnStart, OnTick, Receive, Send, StopPropagation,
        Branch, CancelDelay, DoN, For, MultiGate, Sequence, SetDelay, Switch, Throttle, WaitAll, While,
        Log, VariableSet, VariableInterpolate, PointerSet, PointerInterpolate, AnimationStart, AnimationStop, AnimationStopAt,
        InputPressed, InputReleased, InputGet, ShowLine, ShowChoices, ShowPrompt,
        SceneLoad, SceneSwitch, SharedGet, SharedSet,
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

    /** A line or a set of choices on show: the node that asked, and when its time runs out. */
    struct UiRequest {
        std::uint32_t node;
        /** Infinity when there is no limit. */
        double deadline;
        bool pickable[4] = {false, false, false, false};
    };

    bool valid_string(int index) const { return ui_ != nullptr && index >= 0 && static_cast<std::size_t>(index) < ui_->strings.size(); }
    void advance_ui();

    enum class LoadState : std::uint8_t { Unloaded, Loading, Loaded };
    /** The index of a linked asset that can be loaded, or -1. */
    int usable_asset(const Value& index) const;
    void switch_now(int asset);
    void advance_scene();

    /** The index of the animation a ref names, or nullopt. */
    std::optional<std::size_t> animation_of(const Value& ref) const;
    double animation_time(const Playback& playback) const;
    /** Poses the animation's nodes at the requested time and moves its playhead there. */
    void apply_animation(std::size_t index, double requested);
    void advance_animations();

    const Value* find_input(std::uint32_t node, std::string_view id);
    Value input(std::uint32_t node, std::string_view id);
    /// The value of an input the node may leave out: an extension operation declares only the sockets it uses.
    Value input_or(std::uint32_t node, std::string_view id, const Value& fallback);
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
    /** The declared shared value a pointer names, or null. */
    const LinkData::Shared* shared_of(std::string_view pointer) const;
    std::string format_log(std::uint32_t node, const std::string& message);

    const Graph& graph_;
    ObjectModel* objects_;
    std::span<const Animation> animations_;
    std::vector<Playback> playbacks_;
    /** The state the host last reported, and the copy of it that this tick's input/get nodes read. */
    std::vector<InputState> input_now_, input_frame_;
    const UiData* ui_;
    const LinkData* links_;
    /** Used when the host gives no store of its own. */
    SharedValues own_shared_;
    SharedValues* shared_;
    std::vector<LoadState> asset_states_;
    /** Nodes whose `done` or `err` follows the end of a load: asset and scene/load node. */
    std::vector<std::pair<int, std::uint32_t>> load_waiters_;
    /** A scene/switch waiting for its asset: the asset (or -1), the node, and whether the asset is ready. */
    int pending_switch_ = -1;
    std::uint32_t switch_node_ = 0;
    bool switch_ready_ = false;
    int switched_to_ = -1;
    std::optional<UiRequest> line_, choices_;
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
