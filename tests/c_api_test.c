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

    if (failures == 0) { printf("C API test passed\n"); }
    return failures == 0 ? 0 : 1;
}
