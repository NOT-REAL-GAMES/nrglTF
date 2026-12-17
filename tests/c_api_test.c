/* SPDX-License-Identifier: Apache-2.0 */
/* Uses only the public header, compiled as C, to prove that the interface is usable from C. */
#include <nrgltf/nrgltf.h>

#include <stdio.h>
#include <string.h>

static int failures = 0;
#define CHECK(expression) do { if (!(expression)) { printf("FAILED line %d: %s\n", __LINE__, #expression); ++failures; } } while (0)

static const char kValid[] =
    "{\"asset\":{\"version\":\"2.0\"},\"extensionsUsed\":[\"KHR_interactivity\"],\"extensions\":{\"KHR_interactivity\":{\"graphs\":[{"
    "\"types\":[{\"signature\":\"int\"}],"
    "\"declarations\":[{\"op\":\"event/onStart\"},{\"op\":\"ui/showLine\",\"extension\":\"NRG_interactivity_ui\",\"inputValueSockets\":{\"text\":{\"type\":0}}}],"
    "\"nodes\":[{\"declaration\":0,\"flows\":{\"out\":{\"node\":1}}},{\"declaration\":1,\"values\":{\"text\":{\"type\":0,\"value\":[0]}}}]}]}}}";

static const char kRejected[] =
    "{\"asset\":{\"version\":\"2.0\"},\"extensions\":{\"KHR_interactivity\":{\"graphs\":[{\"declarations\":[{\"op\":\"math/nope\"}]}]}}}";

/*
 * On start: move node 1 to (1, 2, 3), set variable "count" to 2 + 3, then send the event "done"
 * with that variable as its value "total".
 */
static const char kRunnable[] =
    "{\"nodes\":[{},{\"translation\":[9,9,9]}],\"extensions\":{\"KHR_interactivity\":{\"graphs\":[{"
    "\"types\":[{\"signature\":\"int\"},{\"signature\":\"float3\"}],"
    "\"variables\":[{\"type\":0,\"value\":[0],\"name\":\"count\"}],"
    "\"events\":[{\"id\":\"done\",\"values\":{\"total\":{\"type\":0}}}],"
    "\"declarations\":[{\"op\":\"event/onStart\"},{\"op\":\"math/add\"},{\"op\":\"variable/set\"},{\"op\":\"variable/get\"},"
    "{\"op\":\"event/send\"},{\"op\":\"pointer/set\"}],"
    "\"nodes\":["
    "{\"declaration\":1,\"values\":{\"a\":{\"type\":0,\"value\":[2]},\"b\":{\"type\":0,\"value\":[3]}}},"
    "{\"declaration\":3,\"configuration\":{\"variable\":{\"value\":[0]}}},"
    "{\"declaration\":0,\"flows\":{\"out\":{\"node\":3}}},"
    "{\"declaration\":5,\"configuration\":{\"pointer\":{\"value\":[\"/nodes/[index]/translation\"]},\"type\":{\"value\":[1]}},"
    "\"values\":{\"index\":{\"type\":0,\"value\":[1]},\"value\":{\"type\":1,\"value\":[1,2,3]}},\"flows\":{\"out\":{\"node\":4}}},"
    "{\"declaration\":2,\"configuration\":{\"variables\":{\"value\":[0]}},\"values\":{\"0\":{\"node\":0,\"socket\":\"value\"}},"
    "\"flows\":{\"out\":{\"node\":5}}},"
    "{\"declaration\":4,\"configuration\":{\"event\":{\"value\":[0]}},\"values\":{\"total\":{\"node\":1,\"socket\":\"value\"}}}"
    "]}]}}}";

static int events_seen = 0;
static double event_total = 0;

static void on_event(void* user, const char* event_id, const char* const* value_ids, const nrgltf_value* values, size_t value_count) {
    CHECK(user == &events_seen);
    CHECK(strcmp(event_id, "done") == 0);
    CHECK(value_count == 1 && strcmp(value_ids[0], "total") == 0 && values[0].type == NRGLTF_TYPE_INT);
    if (value_count == 1) { event_total = values[0].numbers[0]; }
    ++events_seen;
}

static void test_runtime(void) {
    nrgltf_asset* asset = NULL;
    nrgltf_runtime* runtime = NULL;
    nrgltf_value value;
    double translation[3] = {0, 0, 0}, rotation[4] = {0, 0, 0, 0};
    nrgltf_camera camera = {{0, 0, 5}, {0, 0, 0, 1}, false, 1.5, 0.5, 0, 0, 0.1, 100};

    CHECK(nrgltf_asset_load_memory(kRunnable, sizeof kRunnable - 1, &asset) == NRGLTF_SUCCESS);
    CHECK(nrgltf_asset_interactivity_status(asset) == NRGLTF_INTERACTIVITY_VALID);
    if (nrgltf_asset_interactivity_status(asset) != NRGLTF_INTERACTIVITY_VALID) { printf("%s\n", nrgltf_asset_interactivity_error(asset)); }
    CHECK(strcmp(nrgltf_graph_variable_name(asset, 0), "count") == 0 && nrgltf_graph_variable_name(asset, 1) == NULL);
    CHECK(strcmp(nrgltf_graph_event_id(asset, 0), "done") == 0 && nrgltf_graph_event_id(asset, 1) == NULL);

    CHECK(nrgltf_runtime_create(asset, &runtime) == NRGLTF_SUCCESS && runtime != NULL);
    nrgltf_runtime_set_event_callback(runtime, on_event, &events_seen);
    CHECK(nrgltf_runtime_scene_node_count(runtime) == 2);
    CHECK(nrgltf_runtime_get_variable(runtime, 0, &value) == NRGLTF_SUCCESS && value.type == NRGLTF_TYPE_INT && value.numbers[0] == 0);
    CHECK(nrgltf_runtime_get_scene_node_transform(runtime, 1, translation, NULL, NULL) == NRGLTF_SUCCESS && translation[0] == 9);

    CHECK(nrgltf_runtime_tick(runtime, 0.5) == NRGLTF_SUCCESS);
    CHECK(nrgltf_runtime_time(runtime) == 0.0);
    CHECK(events_seen == 1 && event_total == 5);
    CHECK(nrgltf_runtime_get_variable(runtime, 0, &value) == NRGLTF_SUCCESS && value.numbers[0] == 5 && value.pointer == NULL);
    CHECK(nrgltf_runtime_get_scene_node_transform(runtime, 1, translation, rotation, NULL) == NRGLTF_SUCCESS);
    CHECK(translation[0] == 1 && translation[1] == 2 && translation[2] == 3 && rotation[3] == 1);

    /* any property can be read by its pointer; the asset has no camera of its own */
    CHECK(nrgltf_runtime_get_property(runtime, "/nodes/1/translation", &value) && value.type == NRGLTF_TYPE_FLOAT3 && value.numbers[2] == 3);
    CHECK(nrgltf_runtime_get_property(runtime, "/nodes.length", &value) && value.type == NRGLTF_TYPE_INT && value.numbers[0] == 2);
    CHECK(!nrgltf_runtime_get_property(runtime, "/materials/0/alphaCutoff", &value));
    CHECK(!nrgltf_runtime_get_scene_camera(runtime, 1.0, &camera));
    nrgltf_runtime_set_active_camera(runtime, &camera);
    CHECK(nrgltf_runtime_get_property(runtime, "/extensions/KHR_interactivity/activeCamera/perspective/yfov", &value) && value.numbers[0] == 0.5);
    nrgltf_runtime_set_active_camera(runtime, NULL);

    /* onStart runs once */
    CHECK(nrgltf_runtime_tick(runtime, 0.5) == NRGLTF_SUCCESS);
    CHECK(nrgltf_runtime_time(runtime) == 0.5 && events_seen == 1);

    CHECK(nrgltf_runtime_tick(runtime, -1.0) == NRGLTF_ERROR_INVALID_ARGUMENT);
    CHECK(nrgltf_runtime_tick(NULL, 0.0) == NRGLTF_ERROR_INVALID_ARGUMENT);
    CHECK(nrgltf_runtime_get_variable(runtime, 1, &value) == NRGLTF_ERROR_INVALID_ARGUMENT);
    CHECK(nrgltf_runtime_get_scene_node_transform(runtime, 2, translation, NULL, NULL) == NRGLTF_ERROR_INVALID_ARGUMENT);
    nrgltf_runtime_destroy(runtime);
    nrgltf_asset_destroy(asset);

    /* an asset without a valid graph has nothing to run */
    CHECK(nrgltf_asset_load_memory("{\"asset\":{}}", 12, &asset) == NRGLTF_SUCCESS);
    CHECK(nrgltf_runtime_create(asset, &runtime) == NRGLTF_ERROR_NO_GRAPH && runtime == NULL);
    nrgltf_asset_destroy(asset);
    nrgltf_runtime_destroy(NULL);
}

/*
 * Pressing action 1 ("Interact") sends "pressed" with the controller; the host's "poke" event
 * comes back as "poked" with its number doubled.
 */
static const char kInteractive[] =
    "{\"extensions\":{\"NRG_interactivity_input\":{\"actions\":[{\"name\":\"Walk\",\"kind\":\"axis2d\",\"hint\":\"move\"},"
    "{\"name\":\"Interact\",\"kind\":\"button\"}]},"
    "\"KHR_interactivity\":{\"graphs\":[{\"types\":[{\"signature\":\"int\"},{\"signature\":\"ref\"}],"
    "\"events\":[{\"id\":\"pressed\",\"values\":{\"who\":{\"type\":0}}},{\"id\":\"poke\",\"values\":{\"n\":{\"type\":0,\"value\":[7]}}},"
    "{\"id\":\"poked\",\"values\":{\"n\":{\"type\":0}}}],"
    "\"declarations\":[{\"op\":\"event/onInputPressed\",\"extension\":\"NRG_interactivity_input\","
    "\"outputValueSockets\":{\"controllerIndex\":{\"type\":0},\"event\":{\"type\":1}}},"
    "{\"op\":\"event/send\"},{\"op\":\"event/receive\"},{\"op\":\"math/add\"}],"
    "\"nodes\":["
    "{\"declaration\":0,\"configuration\":{\"action\":{\"value\":[1]}},\"flows\":{\"out\":{\"node\":1}}},"
    "{\"declaration\":1,\"configuration\":{\"event\":{\"value\":[0]}},\"values\":{\"who\":{\"node\":0,\"socket\":\"controllerIndex\"}}},"
    "{\"declaration\":2,\"configuration\":{\"event\":{\"value\":[1]}},\"flows\":{\"out\":{\"node\":4}}},"
    "{\"declaration\":3,\"values\":{\"a\":{\"node\":2,\"socket\":\"n\"},\"b\":{\"node\":2,\"socket\":\"n\"}}},"
    "{\"declaration\":1,\"configuration\":{\"event\":{\"value\":[2]}},\"values\":{\"n\":{\"node\":3,\"socket\":\"value\"}}}"
    "]}]}}}";

static char last_event[16];
static double last_number;

static void on_any_event(void* user, const char* event_id, const char* const* value_ids, const nrgltf_value* values, size_t value_count) {
    (void)user;
    (void)value_ids;
    strncpy(last_event, event_id, sizeof last_event - 1);
    last_number = value_count > 0 ? values[0].numbers[0] : -1;
}

static void test_host_input(void) {
    nrgltf_asset* asset = NULL;
    nrgltf_runtime* runtime = NULL;
    const char* ids[1] = {"n"};
    nrgltf_value number;

    CHECK(nrgltf_asset_load_memory(kInteractive, sizeof kInteractive - 1, &asset) == NRGLTF_SUCCESS);
    if (nrgltf_asset_interactivity_status(asset) != NRGLTF_INTERACTIVITY_VALID) { printf("%s\n", nrgltf_asset_interactivity_error(asset)); }
    CHECK(nrgltf_asset_input_action_count(asset) == 2);
    CHECK(strcmp(nrgltf_asset_input_action_name(asset, 0), "Walk") == 0 && nrgltf_asset_input_action_kind(asset, 0) == NRGLTF_INPUT_AXIS2D);
    CHECK(strcmp(nrgltf_asset_input_action_hint(asset, 0), "move") == 0 && nrgltf_asset_input_action_hint(asset, 1) == NULL);
    CHECK(nrgltf_asset_input_action_name(asset, 2) == NULL);

    CHECK(nrgltf_runtime_create(asset, &runtime) == NRGLTF_SUCCESS);
    nrgltf_runtime_set_event_callback(runtime, on_any_event, NULL);
    CHECK(nrgltf_runtime_tick(runtime, 0) == NRGLTF_SUCCESS && last_event[0] == 0);

    /* a press reaches the graph on the next tick, once; holding and the other action say nothing */
    CHECK(nrgltf_runtime_set_input(runtime, 1, 3, true, 1, 0) == NRGLTF_SUCCESS);
    CHECK(nrgltf_runtime_set_input(runtime, 0, 0, true, 0.5, 0.5) == NRGLTF_SUCCESS);
    CHECK(last_event[0] == 0);
    CHECK(nrgltf_runtime_tick(runtime, 0.1) == NRGLTF_SUCCESS);
    CHECK(strcmp(last_event, "pressed") == 0 && last_number == 3);
    last_event[0] = 0;
    CHECK(nrgltf_runtime_set_input(runtime, 1, 3, true, 1, 0) == NRGLTF_SUCCESS);
    CHECK(nrgltf_runtime_tick(runtime, 0.1) == NRGLTF_SUCCESS && last_event[0] == 0);
    CHECK(nrgltf_runtime_set_input(runtime, 2, 0, true, 1, 0) == NRGLTF_ERROR_INVALID_ARGUMENT);

    /* an event from the host, with a value and then with the event's default */
    memset(&number, 0, sizeof number);
    number.type = NRGLTF_TYPE_INT;
    number.numbers[0] = 21;
    CHECK(nrgltf_runtime_send_event(runtime, "poke", ids, &number, 1) == NRGLTF_SUCCESS);
    CHECK(nrgltf_runtime_tick(runtime, 0.1) == NRGLTF_SUCCESS);
    CHECK(strcmp(last_event, "poked") == 0 && last_number == 42);
    CHECK(nrgltf_runtime_send_event(runtime, "poke", NULL, NULL, 0) == NRGLTF_SUCCESS);
    CHECK(nrgltf_runtime_tick(runtime, 0.1) == NRGLTF_SUCCESS && last_number == 14);
    CHECK(nrgltf_runtime_send_event(runtime, "nope", NULL, NULL, 0) == NRGLTF_ERROR_INVALID_ARGUMENT);

    nrgltf_runtime_destroy(runtime);
    nrgltf_asset_destroy(asset);
}

/*
 * A two-line conversation: on start a line by speaker 0 with no time limit, then a question with
 * two options; the answer is sent out as the event "answer", along with the locale the graph reads.
 */
static const char kDialogue[] =
    "{\"nodes\":[{}],\"extensions\":{\"NRG_interactivity_ui\":{\"locales\":[\"en\",\"is\"],"
    "\"strings\":[{\"text\":[\"Mara\"]},{\"text\":[\"Hello.\",\"Hall\\u00f3.\"]},{\"text\":[\"Yes\"]},{\"text\":[\"No\",\"Nei\"]}],"
    "\"speakers\":[{\"name\":0,\"node\":0}]},"
    "\"KHR_interactivity\":{\"graphs\":[{\"types\":[{\"signature\":\"int\"},{\"signature\":\"float\"}],"
    "\"events\":[{\"id\":\"answer\",\"values\":{\"choice\":{\"type\":0},\"locale\":{\"type\":0}}}],"
    "\"declarations\":[{\"op\":\"event/onStart\"},"
    "{\"op\":\"ui/showLine\",\"extension\":\"NRG_interactivity_ui\","
    "\"inputValueSockets\":{\"text\":{\"type\":0},\"speaker\":{\"type\":0},\"duration\":{\"type\":1}}},"
    "{\"op\":\"ui/showChoices\",\"extension\":\"NRG_interactivity_ui\","
    "\"inputValueSockets\":{\"text0\":{\"type\":0},\"text1\":{\"type\":0}},\"outputValueSockets\":{\"choice\":{\"type\":0}}},"
    "{\"op\":\"pointer/get\"},{\"op\":\"event/send\"}],"
    "\"nodes\":["
    "{\"declaration\":0,\"flows\":{\"out\":{\"node\":2}}},"
    "{\"declaration\":3,\"configuration\":{\"pointer\":{\"value\":[\"/extensions/NRG_interactivity_ui/locale\"]},\"type\":{\"value\":[0]}}},"
    "{\"declaration\":1,\"values\":{\"text\":{\"type\":0,\"value\":[1]},\"speaker\":{\"type\":0,\"value\":[0]},\"duration\":{\"type\":1,\"value\":[0]}},"
    "\"flows\":{\"done\":{\"node\":3}}},"
    "{\"declaration\":2,\"values\":{\"text0\":{\"type\":0,\"value\":[2]},\"text1\":{\"type\":0,\"value\":[3]}},\"flows\":{\"chosen\":{\"node\":4}}},"
    "{\"declaration\":4,\"configuration\":{\"event\":{\"value\":[0]}},"
    "\"values\":{\"choice\":{\"node\":3,\"socket\":\"choice\"},\"locale\":{\"node\":1,\"socket\":\"value\"}}}"
    "]}]}}}";

static nrgltf_line last_line;
static nrgltf_choices last_choices;
static int lines_shown, questions_shown, hides;
static double last_locale;

static void on_line(void* user, const nrgltf_line* line) { (void)user; last_line = *line; ++lines_shown; }
static void on_choices(void* user, const nrgltf_choices* choices) { (void)user; last_choices = *choices; ++questions_shown; }
static void on_hide(void* user) { (void)user; ++hides; }
static void on_answer(void* user, const char* event_id, const char* const* value_ids, const nrgltf_value* values, size_t value_count) {
    size_t i;
    (void)user;
    strncpy(last_event, event_id, sizeof last_event - 1);
    for (i = 0; i < value_count; ++i) {
        if (strcmp(value_ids[i], "choice") == 0) { last_number = values[i].numbers[0]; }
        if (strcmp(value_ids[i], "locale") == 0) { last_locale = values[i].numbers[0]; }
    }
}

static void test_dialogue(void) {
    nrgltf_asset* asset = NULL;
    nrgltf_runtime* runtime = NULL;
    nrgltf_ui_callbacks callbacks;

    CHECK(nrgltf_asset_load_memory(kDialogue, sizeof kDialogue - 1, &asset) == NRGLTF_SUCCESS);
    if (nrgltf_asset_interactivity_status(asset) != NRGLTF_INTERACTIVITY_VALID) { printf("%s\n", nrgltf_asset_interactivity_error(asset)); }
    CHECK(nrgltf_asset_locale_count(asset) == 2 && strcmp(nrgltf_asset_locale(asset, 1), "is") == 0 && nrgltf_asset_locale(asset, 2) == NULL);
    CHECK(nrgltf_asset_string_count(asset) == 4);
    CHECK(strcmp(nrgltf_asset_string(asset, 3, 1), "Nei") == 0 && strcmp(nrgltf_asset_string(asset, 3, 0), "No") == 0);
    /* a text missing in a locale, or a locale the asset does not have, falls back to the first */
    CHECK(strcmp(nrgltf_asset_string(asset, 2, 1), "Yes") == 0 && strcmp(nrgltf_asset_string(asset, 2, 7), "Yes") == 0);
    CHECK(nrgltf_asset_string(asset, 4, 0) == NULL);
    CHECK(nrgltf_asset_speaker_count(asset) == 1 && nrgltf_asset_speaker_name(asset, 0) == 0 && nrgltf_asset_speaker_node(asset, 0) == 0);
    CHECK(nrgltf_asset_speaker_name(asset, 1) == -1 && nrgltf_asset_speaker_node(asset, 1) == -1);

    CHECK(nrgltf_runtime_create(asset, &runtime) == NRGLTF_SUCCESS);
    memset(&callbacks, 0, sizeof callbacks);
    callbacks.show_line = on_line;
    callbacks.hide_line = on_hide;
    callbacks.show_choices = on_choices;
    callbacks.hide_choices = on_hide;
    nrgltf_runtime_set_ui_callbacks(runtime, &callbacks);
    nrgltf_runtime_set_event_callback(runtime, on_answer, NULL);
    nrgltf_runtime_set_locale(runtime, 1);
    nrgltf_runtime_set_locale(runtime, 5);
    last_event[0] = 0;

    CHECK(nrgltf_runtime_dismiss_line(runtime) == NRGLTF_ERROR_INVALID_ARGUMENT);
    CHECK(nrgltf_runtime_tick(runtime, 0) == NRGLTF_SUCCESS);
    CHECK(lines_shown == 1 && last_line.text == 1 && last_line.speaker == 0 && last_line.duration == 0);
    /* without a time limit the line stays until the player dismisses it */
    CHECK(nrgltf_runtime_tick(runtime, 100) == NRGLTF_SUCCESS && questions_shown == 0);
    CHECK(nrgltf_runtime_choose(runtime, 0) == NRGLTF_ERROR_INVALID_ARGUMENT);
    CHECK(nrgltf_runtime_dismiss_line(runtime) == NRGLTF_SUCCESS);
    CHECK(nrgltf_runtime_tick(runtime, 0.1) == NRGLTF_SUCCESS);
    CHECK(questions_shown == 1 && last_choices.prompt == -1 && last_choices.text[0] == 2 && last_choices.text[1] == 3);
    CHECK(last_choices.text[2] == -1 && last_choices.enabled[1] && !last_choices.enabled[2] && last_choices.timeout == 0);
    CHECK(nrgltf_runtime_choose(runtime, 2) == NRGLTF_ERROR_INVALID_ARGUMENT);
    CHECK(nrgltf_runtime_choose(runtime, 1) == NRGLTF_SUCCESS);
    CHECK(nrgltf_runtime_tick(runtime, 0.1) == NRGLTF_SUCCESS);
    CHECK(strcmp(last_event, "answer") == 0 && last_number == 1 && last_locale == 1);
    /* the host ended both elements itself, so it was never told to hide them */
    CHECK(hides == 0);

    nrgltf_runtime_destroy(runtime);
    nrgltf_asset_destroy(asset);
}

/* Asset A notes where the player leaves through, then switches to its first linked asset. */
static const char kLinked[] =
    "{\"extensions\":{\"NRG_interactivity_scene\":{\"assets\":[{\"uri\":\"harbor.glb\",\"name\":\"Harbor\"},{\"uri\":\"file:///etc/passwd\"}],"
    "\"shared\":[{\"name\":\"entrance\",\"signature\":\"int\",\"value\":[1]}]},"
    "\"KHR_interactivity\":{\"graphs\":[{\"types\":[{\"signature\":\"int\"}],"
    "\"declarations\":[{\"op\":\"event/onStart\"},"
    "{\"op\":\"scene/setShared\",\"extension\":\"NRG_interactivity_scene\",\"inputValueSockets\":{\"value\":{\"type\":0}}},"
    "{\"op\":\"scene/switch\",\"extension\":\"NRG_interactivity_scene\",\"inputValueSockets\":{\"asset\":{\"type\":0}}}],"
    "\"nodes\":["
    "{\"declaration\":0,\"flows\":{\"out\":{\"node\":1}}},"
    "{\"declaration\":1,\"configuration\":{\"shared\":{\"value\":[0]}},\"values\":{\"value\":{\"type\":0,\"value\":[5]}},\"flows\":{\"out\":{\"node\":2}}},"
    "{\"declaration\":2,\"values\":{\"asset\":{\"type\":0,\"value\":[0]}}}"
    "]}]}}}";

static int switched_to = -1;
static void on_switch(void* user, size_t linked_asset) { (void)user; switched_to = (int)linked_asset; }

static void test_linked_assets(void) {
    nrgltf_asset* asset = NULL;
    nrgltf_runtime* first = NULL;
    nrgltf_runtime* second = NULL;
    nrgltf_scene_callbacks callbacks;
    nrgltf_value value;

    CHECK(nrgltf_asset_load_memory(kLinked, sizeof kLinked - 1, &asset) == NRGLTF_SUCCESS);
    if (nrgltf_asset_interactivity_status(asset) != NRGLTF_INTERACTIVITY_VALID) { printf("%s\n", nrgltf_asset_interactivity_error(asset)); }
    CHECK(nrgltf_asset_linked_asset_count(asset) == 2);
    CHECK(strcmp(nrgltf_asset_linked_asset_uri(asset, 0), "harbor.glb") == 0 && strcmp(nrgltf_asset_linked_asset_name(asset, 0), "Harbor") == 0);
    /* a URI with a scheme is not handed out */
    CHECK(nrgltf_asset_linked_asset_uri(asset, 1) == NULL && nrgltf_asset_linked_asset_name(asset, 1) == NULL && nrgltf_asset_linked_asset_uri(asset, 2) == NULL);

    CHECK(nrgltf_runtime_create(asset, &first) == NRGLTF_SUCCESS);
    memset(&callbacks, 0, sizeof callbacks);
    callbacks.switch_asset = on_switch;
    nrgltf_runtime_set_scene_callbacks(first, &callbacks);
    CHECK(nrgltf_runtime_get_shared(first, "entrance", &value) == NRGLTF_SUCCESS && value.type == NRGLTF_TYPE_INT && value.numbers[0] == 1);
    CHECK(nrgltf_runtime_get_shared(first, "nope", &value) == NRGLTF_ERROR_INVALID_ARGUMENT);
    CHECK(nrgltf_runtime_switch_target(first) == -1);

    /* the host loads as part of switching, so the switch happens in the tick that asks for it */
    CHECK(nrgltf_runtime_tick(first, 0) == NRGLTF_SUCCESS);
    CHECK(switched_to == 0 && nrgltf_runtime_switch_target(first) == 0);
    CHECK(nrgltf_runtime_asset_loaded(first, 7, true) == NRGLTF_ERROR_INVALID_ARGUMENT);

    /* the runtime of the next asset starts from its own initial value until it adopts the session's */
    CHECK(nrgltf_runtime_create(asset, &second) == NRGLTF_SUCCESS);
    CHECK(nrgltf_runtime_get_shared(second, "entrance", &value) == NRGLTF_SUCCESS && value.numbers[0] == 1);
    CHECK(nrgltf_runtime_adopt_shared(second, first) == NRGLTF_SUCCESS);
    CHECK(nrgltf_runtime_get_shared(second, "entrance", &value) == NRGLTF_SUCCESS && value.numbers[0] == 5);
    nrgltf_runtime_destroy(first);

    /* restoring a saved game: the type has to be the declared one */
    memset(&value, 0, sizeof value);
    value.type = NRGLTF_TYPE_FLOAT;
    value.numbers[0] = 2;
    CHECK(nrgltf_runtime_set_shared(second, "entrance", &value) == NRGLTF_ERROR_INVALID_ARGUMENT);
    value.type = NRGLTF_TYPE_INT;
    CHECK(nrgltf_runtime_set_shared(second, "entrance", &value) == NRGLTF_SUCCESS);
    CHECK(nrgltf_runtime_get_shared(second, "entrance", &value) == NRGLTF_SUCCESS && value.numbers[0] == 2);

    nrgltf_runtime_destroy(second);
    nrgltf_asset_destroy(asset);
}

int main(void) {
    nrgltf_asset* asset = NULL;

    CHECK(strcmp(nrgltf_version_string(), "0.1.0") == 0);
    CHECK(nrgltf_operation_count() > 100);
    CHECK(nrgltf_operation_name(0) != NULL && nrgltf_operation_name(nrgltf_operation_count()) == NULL);

    CHECK(nrgltf_asset_load_memory(kValid, sizeof kValid - 1, &asset) == NRGLTF_SUCCESS);
    CHECK(nrgltf_asset_interactivity_status(asset) == NRGLTF_INTERACTIVITY_VALID);
    CHECK(strcmp(nrgltf_asset_interactivity_error(asset), "") == 0);
    CHECK(nrgltf_graph_type_count(asset) == 1 && nrgltf_graph_declaration_count(asset) == 2 && nrgltf_graph_node_count(asset) == 2);
    CHECK(nrgltf_graph_variable_count(asset) == 0 && nrgltf_graph_event_count(asset) == 0);
    CHECK(strcmp(nrgltf_graph_declaration_operation(asset, 1), "ui/showLine") == 0);
    CHECK(strcmp(nrgltf_graph_declaration_extension(asset, 1), "NRG_interactivity_ui") == 0);
    CHECK(nrgltf_graph_declaration_extension(asset, 0) == NULL);
    CHECK(nrgltf_graph_declaration_operation(asset, 2) == NULL);
    CHECK(nrgltf_graph_node_declaration(asset, 1) == 1);
    nrgltf_asset_destroy(asset);

    CHECK(nrgltf_asset_load_memory(kRejected, sizeof kRejected - 1, &asset) == NRGLTF_SUCCESS);
    CHECK(nrgltf_asset_interactivity_status(asset) == NRGLTF_INTERACTIVITY_REJECTED);
    CHECK(strstr(nrgltf_asset_interactivity_error(asset), "math/nope") != NULL);
    CHECK(nrgltf_graph_declaration_count(asset) == 0);
    nrgltf_asset_destroy(asset);

    CHECK(nrgltf_asset_load_memory("{\"asset\":{}}", 12, &asset) == NRGLTF_SUCCESS);
    CHECK(nrgltf_asset_interactivity_status(asset) == NRGLTF_INTERACTIVITY_NONE);
    nrgltf_asset_destroy(asset);

    CHECK(nrgltf_asset_load_memory("not json", 8, &asset) == NRGLTF_ERROR_NOT_GLTF && asset == NULL);
    CHECK(nrgltf_asset_load_memory(NULL, 4, &asset) == NRGLTF_ERROR_INVALID_ARGUMENT);
    CHECK(nrgltf_asset_load_memory(kValid, sizeof kValid - 1, NULL) == NRGLTF_ERROR_INVALID_ARGUMENT);
    CHECK(nrgltf_asset_load_file("/nonexistent/file.glb", &asset) == NRGLTF_ERROR_IO && asset == NULL);
    CHECK(nrgltf_asset_interactivity_status(NULL) == NRGLTF_INTERACTIVITY_NONE);
    nrgltf_asset_destroy(NULL);

    test_runtime();
    test_host_input();
    test_dialogue();
    test_linked_assets();

    if (failures == 0) { printf("C API test passed\n"); }
    return failures == 0 ? 0 : 1;
}
