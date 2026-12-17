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

    if (failures == 0) { printf("C API test passed\n"); }
    return failures == 0 ? 0 : 1;
}
