# nrglTF

An engine-agnostic runtime for interactive glTF assets. nrglTF reads a glTF file's
[`KHR_interactivity`](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_interactivity)
behavior graph, so that the same file can be played in any engine that links this library.

It is a self-contained package: C++23 inside, a plain C interface outside
([`include/nrgltf/nrgltf.h`](include/nrgltf/nrgltf.h)), and no dependency on a renderer.

## Status

Early, but it runs. This version loads `.gltf` and `.glb` files, validates the default
interactivity graph by the rules of the specification and runs it: events, variables, flow
control, delays, interpolation, animations, the math and type operations, and reading and writing
the scene through the glTF Object Model (nodes, materials, lights, cameras, morph target weights).

| | |
|---|---|
| Reading and validating graphs | Done. Checked against every asset of [glTF-Test-Assets-Interactivity](https://github.com/KhronosGroup/glTF-Test-Assets-Interactivity): all valid graphs are accepted and all invalid ones are rejected. |
| Running graphs | Every core operation runs. 157 of the 158 indexed test assets pass by their own pass and fail events (1134 of 1135 sub-tests). The one exception is explained in [`tests/known_failures.txt`](tests/known_failures.txt): the asset reads `/scene` with a type the Object Model does not give it. The assets that need simulated hover and select, or two files at once, are not run yet. |
| Scene data (object model pointers, animation) | Nodes (transforms, matrices, hierarchy, morph target weights, visibility, selectability and hoverability flags), scenes, meshes, skins, materials with the ratified material extensions and texture transforms, cameras, punctual lights, the active camera, and the asset capability and limit properties. Animations of node translation, rotation and scale play; their data is read from the `.glb`, from `data:` URIs and from files beside the asset. Animated morph target weights, sparse accessors and `KHR_animation_pointer` are not started. |
| Sending events into a graph from the host | Done: `nrgltf_runtime_send_event`. |
| `NRG_interactivity_input` | Runs. The host lists the asset's input actions, binds them, and reports their state with `nrgltf_runtime_set_input`; pressed and released events and `input/get` work. |
| `NRG_interactivity_ui` | Runs. The host reads the string table and speakers, presents lines, choices and prompts through `nrgltf_runtime_set_ui_callbacks`, and answers with `nrgltf_runtime_dismiss_line` and `nrgltf_runtime_choose`; the runtime keeps the time limits. |
| `NRG_interactivity_scene` | Runs. The host lists the linked assets, prepares and switches to them through `nrgltf_runtime_set_scene_callbacks`, and carries shared values to the next asset's runtime with `nrgltf_runtime_adopt_shared`. The runtime opens no files itself. |
| WebAssembly build | Builds with Emscripten to `nrgltf.mjs` + `nrgltf.wasm`, an ES module that exports the whole C interface. All tests, including the Khronos assets, pass under Node. A friendlier JavaScript wrapper and the authoring tool integration are next. |

## Building

Requires CMake 3.24 or newer and a C++23 compiler. [simdjson](https://github.com/simdjson/simdjson)
is fetched at configure time unless an installed copy is found.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

To run the conformance tests as well, point the build at a checkout of the Khronos test assets.
One test loads every asset and checks that it is accepted or rejected as it should be; the other
runs the test graphs and fails when an asset outside `tests/known_failures.txt` fails, or when a
listed one starts to pass:

```sh
git clone https://github.com/KhronosGroup/glTF-Test-Assets-Interactivity
cmake -S . -B build -DNRGLTF_CONFORMANCE_ASSETS_DIR=$PWD/glTF-Test-Assets-Interactivity
```

Pass `-DBUILD_SHARED_LIBS=ON` for a shared library. simdjson is linked into it, so it is a single file.

### WebAssembly

With the [Emscripten SDK](https://emscripten.org/docs/getting_started/downloads.html) active (tested with 7.0.5):

```sh
emcmake cmake -S . -B build-wasm -DCMAKE_BUILD_TYPE=Release
cmake --build build-wasm
ctest --test-dir build-wasm
```

This gives `build-wasm/nrgltf.mjs` and `nrgltf.wasm`. The module runs in browsers, workers and Node and
exports every function of the C header with a leading underscore, next to `_malloc`, `_free` and
Emscripten's helpers for strings and callbacks:

```js
import createNrgltf from './nrgltf.mjs';
const nrgltf = await createNrgltf();
console.log(nrgltf.UTF8ToString(nrgltf._nrgltf_version_string()));
```

[`tests/wasm_module_test.mjs`](tests/wasm_module_test.mjs) loads an asset, runs it and receives an event this way.

## Using it

```c
#include <nrgltf/nrgltf.h>

static void on_event(void* user, const char* event_id, const char* const* value_ids,
                     const nrgltf_value* values, size_t value_count) {
    printf("the graph sent %s\n", event_id);
}

nrgltf_asset* asset = NULL;
if (nrgltf_asset_load_file("scene.glb", &asset) == NRGLTF_SUCCESS) {
    nrgltf_runtime* runtime = NULL;
    if (nrgltf_runtime_create(asset, &runtime) == NRGLTF_SUCCESS) {
        nrgltf_runtime_set_event_callback(runtime, on_event, NULL);
        /* once per frame, with the time that has passed */
        nrgltf_runtime_tick(runtime, 1.0 / 60.0);

        /* where the graph has left node 0, and anything else it may have changed */
        double translation[3], rotation[4], scale[3];
        nrgltf_runtime_get_scene_node_transform(runtime, 0, translation, rotation, scale);
        nrgltf_value color;
        if (nrgltf_runtime_get_property(runtime, "/materials/0/pbrMetallicRoughness/baseColorFactor", &color)) {
            /* color.numbers holds r, g, b, a */
        }
        nrgltf_runtime_destroy(runtime);
    } else if (nrgltf_asset_interactivity_status(asset) == NRGLTF_INTERACTIVITY_REJECTED) {
        printf("graph rejected: %s\n", nrgltf_asset_interactivity_error(asset));
    }
    nrgltf_asset_destroy(asset);
}
```

The runtime keeps no clock of its own: time passes only through `nrgltf_runtime_tick`, so the
host sets the pace and a test can run a minute of graph time in an instant.

From another CMake project:

```cmake
add_subdirectory(nrglTF)
target_link_libraries(my_engine PRIVATE nrgltf::nrgltf)
```

## Generated tables

`src/operations.inc` lists every operation with its sockets and accepted types, and
`src/material_properties.inc` lists the material properties of the glTF Object Model with their
types and defaults. Both are generated from the Khronos authoring tool's metadata:

```sh
python3 tools/generate_operations.py path/to/glTF-InteractivityGraph-AuthoringTool/src/BasicBehaveEngine/generated/interactivitySchemas.ts > src/operations.inc
python3 tools/generate_material_properties.py path/to/glTF-InteractivityGraph-AuthoringTool/src/objectModel/generated/glTFSchemaMetadata.ts > src/material_properties.inc
```

## License

Apache-2.0. See [LICENSE](LICENSE).
