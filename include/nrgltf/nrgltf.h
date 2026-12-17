/*
 * nrglTF: an engine-agnostic runtime for interactive glTF assets (KHR_interactivity).
 *
 * This header is the whole public interface. It is plain C so that any engine or language can
 * bind to it; the implementation is C++ and has no dependency on a renderer.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef NRGLTF_H
#define NRGLTF_H

#include <stdbool.h>
#include <stddef.h>

#if defined(NRGLTF_SHARED)
#  if defined(_WIN32)
#    if defined(NRGLTF_BUILDING)
#      define NRGLTF_API __declspec(dllexport)
#    else
#      define NRGLTF_API __declspec(dllimport)
#    endif
#  else
#    define NRGLTF_API __attribute__((visibility("default")))
#  endif
#else
#  define NRGLTF_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define NRGLTF_VERSION_MAJOR 0
#define NRGLTF_VERSION_MINOR 1
#define NRGLTF_VERSION_PATCH 0

/** The library version as "major.minor.patch". */
NRGLTF_API const char* nrgltf_version_string(void);

typedef enum nrgltf_result {
    NRGLTF_SUCCESS = 0,
    NRGLTF_ERROR_INVALID_ARGUMENT = 1,
    /** The file could not be read. */
    NRGLTF_ERROR_IO = 2,
    /** The data is neither a .glb container nor glTF JSON. */
    NRGLTF_ERROR_NOT_GLTF = 3,
    NRGLTF_ERROR_OUT_OF_MEMORY = 4,
    /** The asset has no valid interactivity graph to run. */
    NRGLTF_ERROR_NO_GRAPH = 5,
    /** The library failed in a way it should not; the object it was called on must not be used further. */
    NRGLTF_ERROR_INTERNAL = 6
} nrgltf_result;

/** A short English description of a result code. Never NULL. */
NRGLTF_API const char* nrgltf_result_string(nrgltf_result result);

/** A loaded glTF asset. Immutable once loaded, so it may be read from several threads. */
typedef struct nrgltf_asset nrgltf_asset;

/**
 * Loads a .gltf or .glb file. On success `*asset` receives an asset that the caller releases with
 * nrgltf_asset_destroy; on failure `*asset` is set to NULL.
 *
 * An asset whose KHR_interactivity data is invalid still loads successfully: the specification
 * asks for such an asset to be shown without running any graph. See
 * nrgltf_asset_interactivity_status.
 */
NRGLTF_API nrgltf_result nrgltf_asset_load_file(const char* path, nrgltf_asset** asset);

/** Like nrgltf_asset_load_file, for a .gltf or .glb held in memory. The data is not retained. */
NRGLTF_API nrgltf_result nrgltf_asset_load_memory(const void* data, size_t size, nrgltf_asset** asset);

/** Releases an asset. NULL is accepted. */
NRGLTF_API void nrgltf_asset_destroy(nrgltf_asset* asset);

typedef enum nrgltf_interactivity_status {
    /** The asset has no KHR_interactivity extension. */
    NRGLTF_INTERACTIVITY_NONE = 0,
    /** The default graph passed validation. */
    NRGLTF_INTERACTIVITY_VALID = 1,
    /** The extension or its default graph is invalid; no graph may run. */
    NRGLTF_INTERACTIVITY_REJECTED = 2
} nrgltf_interactivity_status;

NRGLTF_API nrgltf_interactivity_status nrgltf_asset_interactivity_status(const nrgltf_asset* asset);

/**
 * Why the interactivity data was rejected. Empty unless the status is
 * NRGLTF_INTERACTIVITY_REJECTED. The string lives as long as the asset.
 */
NRGLTF_API const char* nrgltf_asset_interactivity_error(const nrgltf_asset* asset);

/*
 * The default graph, which is the only graph of an asset that runs. Every function below returns
 * 0 or NULL unless the status is NRGLTF_INTERACTIVITY_VALID and the index is in range.
 */

NRGLTF_API size_t nrgltf_graph_type_count(const nrgltf_asset* asset);
NRGLTF_API size_t nrgltf_graph_variable_count(const nrgltf_asset* asset);
NRGLTF_API size_t nrgltf_graph_event_count(const nrgltf_asset* asset);
NRGLTF_API size_t nrgltf_graph_declaration_count(const nrgltf_asset* asset);
NRGLTF_API size_t nrgltf_graph_node_count(const nrgltf_asset* asset);

/** The operation a declaration names, such as "math/add". */
NRGLTF_API const char* nrgltf_graph_declaration_operation(const nrgltf_asset* asset, size_t declaration);

/** The extension that defines a declaration's operation, or NULL for a core operation. */
NRGLTF_API const char* nrgltf_graph_declaration_extension(const nrgltf_asset* asset, size_t declaration);

/** The index of the declaration a node instantiates. */
NRGLTF_API size_t nrgltf_graph_node_declaration(const nrgltf_asset* asset, size_t node);

/** The name of a variable of the default graph, or NULL when it has none or is out of range. */
NRGLTF_API const char* nrgltf_graph_variable_name(const nrgltf_asset* asset, size_t variable);

/** The id of a custom event of the default graph, or NULL when it has none or is out of range. */
NRGLTF_API const char* nrgltf_graph_event_id(const nrgltf_asset* asset, size_t event);

/*
 * Running the default graph.
 *
 * A runtime holds the state of one running graph: its variables, pending delays and
 * interpolations, and the node transforms the graph changes. It keeps no clock of its own. The
 * host calls nrgltf_runtime_tick once per frame with the time that has passed, which also lets a
 * test run a minute of graph time in an instant. A runtime must be used from one thread at a time.
 */

typedef enum nrgltf_type {
    NRGLTF_TYPE_BOOL = 0,
    NRGLTF_TYPE_INT = 1,
    NRGLTF_TYPE_FLOAT = 2,
    NRGLTF_TYPE_FLOAT2 = 3,
    NRGLTF_TYPE_FLOAT3 = 4,
    NRGLTF_TYPE_FLOAT4 = 5,
    NRGLTF_TYPE_FLOAT2X2 = 6,
    NRGLTF_TYPE_FLOAT3X3 = 7,
    NRGLTF_TYPE_FLOAT4X4 = 8,
    NRGLTF_TYPE_REF = 9,
    NRGLTF_TYPE_CUSTOM = 10
} nrgltf_type;

/**
 * A value of a variable or an event. `numbers` holds one entry per component: a bool is 0 or 1,
 * an int is a whole number, matrices are column-major. `pointer` is the JSON pointer of a ref, or
 * NULL for a null ref and for every other type; it is only valid until the function that
 * returned it is called again on the same runtime, or until the callback that received it returns.
 */
typedef struct nrgltf_value {
    nrgltf_type type;
    double numbers[16];
    const char* pointer;
} nrgltf_value;

typedef struct nrgltf_runtime nrgltf_runtime;

/**
 * Creates a runtime for the asset's default graph. Fails with NRGLTF_ERROR_NO_GRAPH unless the
 * interactivity status is NRGLTF_INTERACTIVITY_VALID. The asset must outlive the runtime.
 */
NRGLTF_API nrgltf_result nrgltf_runtime_create(const nrgltf_asset* asset, nrgltf_runtime** runtime);

/** Releases a runtime. NULL is accepted. */
NRGLTF_API void nrgltf_runtime_destroy(nrgltf_runtime* runtime);

/**
 * Called when the graph sends a custom event that has an id. `value_ids[i]` names `values[i]`.
 * The arguments are only valid during the call, and the runtime must not be ticked or destroyed
 * from inside it.
 */
typedef void (*nrgltf_event_callback)(void* user, const char* event_id, const char* const* value_ids,
                                      const nrgltf_value* values, size_t value_count);

/** Called by debug/log. Severity 0 is the least severe. The same limits as for events apply. */
typedef void (*nrgltf_log_callback)(void* user, int severity, const char* message);

NRGLTF_API void nrgltf_runtime_set_event_callback(nrgltf_runtime* runtime, nrgltf_event_callback callback, void* user);
NRGLTF_API void nrgltf_runtime_set_log_callback(nrgltf_runtime* runtime, nrgltf_log_callback callback, void* user);

/**
 * Advances graph time by `delta_seconds` and runs one tick. The first tick runs event/onStart and
 * does not advance time. A negative or NaN delta is an invalid argument.
 */
NRGLTF_API nrgltf_result nrgltf_runtime_tick(nrgltf_runtime* runtime, double delta_seconds);

/** The graph time in seconds: the sum of the deltas of every tick but the first. */
NRGLTF_API double nrgltf_runtime_time(const nrgltf_runtime* runtime);

/** Reads the current value of a variable of the graph. */
NRGLTF_API nrgltf_result nrgltf_runtime_get_variable(nrgltf_runtime* runtime, size_t variable, nrgltf_value* value);

/** The number of nodes of the glTF scene (not of the graph). */
NRGLTF_API size_t nrgltf_runtime_scene_node_count(const nrgltf_runtime* runtime);

/**
 * Reads a scene node's current local transform, as the graph has left it. Any of the three
 * outputs may be NULL. The rotation is a quaternion (x, y, z, w).
 */
NRGLTF_API nrgltf_result nrgltf_runtime_get_scene_node_transform(const nrgltf_runtime* runtime, size_t node,
                                                                double translation[3], double rotation[4], double scale[3]);

/**
 * Reads any property of the glTF Object Model by its JSON pointer, as the graph has left it: for
 * example "/materials/0/pbrMetallicRoughness/baseColorFactor",
 * "/extensions/KHR_lights_punctual/lights/1/intensity" or "/nodes/4/weights/0". Returns false
 * when the pointer does not resolve. A host calls this after a tick for what it draws.
 */
NRGLTF_API bool nrgltf_runtime_get_property(nrgltf_runtime* runtime, const char* pointer, nrgltf_value* value);

/**
 * The camera the host renders with. A graph can read it but never change it. For a perspective
 * camera `aspect_ratio` and `yfov` count, for an orthographic one `xmag` and `ymag`.
 */
typedef struct nrgltf_camera {
    double position[3];
    /** A quaternion (x, y, z, w). */
    double rotation[4];
    bool orthographic;
    double aspect_ratio, yfov;
    double xmag, ymag;
    double znear, zfar;
} nrgltf_camera;

/**
 * Tells the runtime which camera is in use; call it again whenever the camera moves. NULL means
 * there is none, in which case a graph reads NaN for every camera property, as it does until the
 * first call.
 */
NRGLTF_API void nrgltf_runtime_set_active_camera(nrgltf_runtime* runtime, const nrgltf_camera* camera);

/**
 * The view of the first camera node in the asset's default scene, at its current place, for a
 * viewport of the given aspect ratio (used when the camera does not fix its own). Returns false
 * when the scene has no camera. A host that follows the asset's camera passes the result to
 * nrgltf_runtime_set_active_camera each frame.
 */
NRGLTF_API bool nrgltf_runtime_get_scene_camera(const nrgltf_runtime* runtime, double aspect_ratio, nrgltf_camera* camera);

/**
 * Sends a custom event into the graph, as event/send does from inside it: every event/receive
 * node of that event runs on the next tick. `value_ids[i]` names `values[i]`; a value the event
 * declares but that is left out, or given with another type, takes the event's default. Fails
 * with NRGLTF_ERROR_INVALID_ARGUMENT when the graph declares no event with this id.
 */
NRGLTF_API nrgltf_result nrgltf_runtime_send_event(nrgltf_runtime* runtime, const char* event_id, const char* const* value_ids,
                                                  const nrgltf_value* values, size_t value_count);

/*
 * Input actions (NRG_interactivity_input).
 *
 * An asset declares abstract controls such as "Interact" or "Walk" and never names a key or a
 * device. The host reads the list, binds each action to what its platform offers, and reports
 * the state of each action as it changes.
 */

typedef enum nrgltf_input_kind {
    /** Pressed or released. */
    NRGLTF_INPUT_BUTTON = 0,
    /** One number in [-1, 1]. */
    NRGLTF_INPUT_AXIS1D = 1,
    /** Two numbers, each in [-1, 1]. */
    NRGLTF_INPUT_AXIS2D = 2
} nrgltf_input_kind;

NRGLTF_API size_t nrgltf_asset_input_action_count(const nrgltf_asset* asset);

/** The name to show the player in a binding screen, or NULL when out of range. */
NRGLTF_API const char* nrgltf_asset_input_action_name(const nrgltf_asset* asset, size_t action);

NRGLTF_API nrgltf_input_kind nrgltf_asset_input_action_kind(const nrgltf_asset* asset, size_t action);

/**
 * The conventional control the author has in mind ("confirm", "cancel", "menu", "next",
 * "previous", "move" or "look"), or NULL when the action has none or is out of range.
 */
NRGLTF_API const char* nrgltf_asset_input_action_hint(const nrgltf_asset* asset, size_t action);

/**
 * Reports the state of an input action. Call it when the state changes, or every frame.
 * `pressed` is whether the control is held; for an axis the host decides at what magnitude that
 * is. `x` and `y` are the value: a button gives (1, 0) or (0, 0), an axis1d uses `x` alone.
 * `controller` tells several players apart; pass 0 when there is one. A change of `pressed` runs
 * the action's pressed or released events on the next tick.
 */
NRGLTF_API nrgltf_result nrgltf_runtime_set_input(nrgltf_runtime* runtime, size_t action, int controller, bool pressed, double x, double y);

/*
 * Text, dialogue and choices (NRG_interactivity_ui).
 *
 * An asset carries a string table and asks for interface elements by meaning: show this line,
 * ask this question, label that node. It says nothing about layout or style. The host draws each
 * request its own way and reports what the player did.
 */

/** The number of languages the asset's text comes in. */
NRGLTF_API size_t nrgltf_asset_locale_count(const nrgltf_asset* asset);

/** The BCP 47 tag of a locale, such as "en" or "is", or NULL when out of range. */
NRGLTF_API const char* nrgltf_asset_locale(const nrgltf_asset* asset, size_t locale);

NRGLTF_API size_t nrgltf_asset_string_count(const nrgltf_asset* asset);

/**
 * A text of the string table as UTF-8, in the given locale. A text the asset does not give in
 * that locale comes in the first one. NULL when the string index is out of range.
 */
NRGLTF_API const char* nrgltf_asset_string(const nrgltf_asset* asset, size_t string, size_t locale);

NRGLTF_API size_t nrgltf_asset_speaker_count(const nrgltf_asset* asset);

/** The string index of a speaker's name, or -1 when it has none or is out of range. */
NRGLTF_API int nrgltf_asset_speaker_name(const nrgltf_asset* asset, size_t speaker);

/** The glTF node a speaker is, for placing a bubble or turning a camera, or -1 when it has none. */
NRGLTF_API int nrgltf_asset_speaker_node(const nrgltf_asset* asset, size_t speaker);

/** One line of text to present. */
typedef struct nrgltf_line {
    /** String index of the line. */
    int text;
    /** Speaker index, or -1 when nobody is named. */
    int speaker;
    /** Seconds the line is meant to stay, or 0 for until the player dismisses it. */
    double duration;
} nrgltf_line;

/** A question with up to four options, to present in slot order. */
typedef struct nrgltf_choices {
    /** String index of the question, or -1 when there is none. */
    int prompt;
    /** String index of each option, or -1 where the slot is empty. */
    int text[4];
    /** Whether each option can be picked. A disabled option may be shown as unavailable or hidden. */
    bool enabled[4];
    /** Seconds the player has, or 0 for no limit. */
    double timeout;
} nrgltf_choices;

/**
 * The functions a host gives the runtime to present interface elements. Any of them may be NULL;
 * an operation whose show function is missing takes its `err` flow, as it does when no callbacks
 * are set at all.
 *
 * The runtime keeps the time limits itself. It calls a hide function when an element goes away
 * for a reason the host did not cause: its time ran out or the graph cancelled it. It does not
 * call hide after nrgltf_runtime_dismiss_line or nrgltf_runtime_choose, nor before showing a new
 * line or question in place of the old one. The functions are called during nrgltf_runtime_tick
 * and must not tick or destroy the runtime.
 */
typedef struct nrgltf_ui_callbacks {
    void* user;
    void (*show_line)(void* user, const nrgltf_line* line);
    void (*hide_line)(void* user);
    void (*show_choices)(void* user, const nrgltf_choices* choices);
    void (*hide_choices)(void* user);
    /** Attach a short label to a node; `action` is an input action to show beside it, or -1. */
    void (*show_prompt)(void* user, int node, int text, int action);
    void (*hide_prompt)(void* user, int node);
} nrgltf_ui_callbacks;

/** Sets the functions that present interface elements. The struct is copied. NULL removes them. */
NRGLTF_API void nrgltf_runtime_set_ui_callbacks(nrgltf_runtime* runtime, const nrgltf_ui_callbacks* callbacks);

/**
 * Tells the graph that the player dismissed the line on show; what follows the line runs on the
 * next tick. Fails with NRGLTF_ERROR_INVALID_ARGUMENT when no line is on show.
 */
NRGLTF_API nrgltf_result nrgltf_runtime_dismiss_line(nrgltf_runtime* runtime);

/**
 * Tells the graph which option (0 to 3) the player picked; what follows runs on the next tick.
 * Fails with NRGLTF_ERROR_INVALID_ARGUMENT when no question is on show or the option is empty
 * or disabled.
 */
NRGLTF_API nrgltf_result nrgltf_runtime_choose(nrgltf_runtime* runtime, int option);

/**
 * Tells the graph which locale the host shows text in, which a graph can read. It does not
 * change what nrgltf_asset_string returns. Out-of-range values are ignored. The default is 0.
 */
NRGLTF_API void nrgltf_runtime_set_locale(nrgltf_runtime* runtime, size_t locale);

/*
 * Linked assets and shared values (NRG_interactivity_scene).
 *
 * A game is usually more than one asset. An asset lists the others it can lead to; its graph asks
 * the host to prepare one and to switch to it. The runtime opens no files itself. After a switch
 * the graph has ended: the host loads the linked asset, creates a runtime for it, hands over the
 * shared values with nrgltf_runtime_adopt_shared, and destroys the old runtime.
 */

/** The number of linked assets the asset lists. */
NRGLTF_API size_t nrgltf_asset_linked_asset_count(const nrgltf_asset* asset);

/**
 * The relative URI of a linked asset, to resolve against the asset that lists it. NULL when out
 * of range, and also when the entry's URI is missing, absolute or has a scheme; the runtime
 * refuses to load or switch to such an entry.
 */
NRGLTF_API const char* nrgltf_asset_linked_asset_uri(const nrgltf_asset* asset, size_t linked_asset);

/** The display name of a linked asset, or NULL when it has none or is out of range. */
NRGLTF_API const char* nrgltf_asset_linked_asset_name(const nrgltf_asset* asset, size_t linked_asset);

/**
 * The functions a host gives the runtime to move between assets. They are called during
 * nrgltf_runtime_tick and must not tick or destroy the runtime.
 *
 * load_asset: start preparing the linked asset, and answer with nrgltf_runtime_asset_loaded, from
 * inside the call or any time later. May be NULL when the host loads as part of switching; then
 * scene/load takes its `err` flow and scene/switch calls switch_asset straight away.
 *
 * switch_asset: the graph has ended and the linked asset is to take its place. When this is NULL,
 * scene/switch takes its `err` flow.
 */
typedef struct nrgltf_scene_callbacks {
    void* user;
    void (*load_asset)(void* user, size_t linked_asset);
    void (*switch_asset)(void* user, size_t linked_asset);
} nrgltf_scene_callbacks;

/** Sets the functions that move between assets. The struct is copied. NULL removes them. */
NRGLTF_API void nrgltf_runtime_set_scene_callbacks(nrgltf_runtime* runtime, const nrgltf_scene_callbacks* callbacks);

/**
 * Tells the graph that a linked asset is ready, or that preparing it failed. Nodes waiting for it
 * continue on the next tick. A host may also report an asset it prepared without being asked.
 */
NRGLTF_API nrgltf_result nrgltf_runtime_asset_loaded(nrgltf_runtime* runtime, size_t linked_asset, bool success);

/**
 * The linked asset the graph switched to, or -1 while it is still running. Once this is not -1,
 * ticking does nothing; a host that prefers polling to the switch_asset callback checks it after
 * each tick.
 */
NRGLTF_API int nrgltf_runtime_switch_target(const nrgltf_runtime* runtime);

/**
 * Reads a shared value the asset declares, by name. Fails with NRGLTF_ERROR_INVALID_ARGUMENT when
 * the asset declares no usable value of that name.
 */
NRGLTF_API nrgltf_result nrgltf_runtime_get_shared(const nrgltf_runtime* runtime, const char* name, nrgltf_value* value);

/**
 * Writes a shared value the asset declares, for example when restoring a saved game. The type of
 * `value` must be the declared one.
 */
NRGLTF_API nrgltf_result nrgltf_runtime_set_shared(nrgltf_runtime* runtime, const char* name, const nrgltf_value* value);

/**
 * Hands the shared values of one runtime to another: every value `from` holds, including those it
 * carried over from earlier assets, replaces the initial value in `runtime` where name and type
 * match, and is kept for later assets where they do not. Call it before the first tick of
 * `runtime`.
 */
NRGLTF_API nrgltf_result nrgltf_runtime_adopt_shared(nrgltf_runtime* runtime, const nrgltf_runtime* from);

/*
 * The operations this version of the library knows the sockets of.
 */

NRGLTF_API size_t nrgltf_operation_count(void);

/** The name of a known operation, in alphabetical order, or NULL when out of range. */
NRGLTF_API const char* nrgltf_operation_name(size_t index);

/** The extension that defines a known operation, or NULL for a core operation. */
NRGLTF_API const char* nrgltf_operation_extension(size_t index);

#ifdef __cplusplus
}
#endif

#endif /* NRGLTF_H */
