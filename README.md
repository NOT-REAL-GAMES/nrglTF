# nrglTF

An engine-agnostic runtime for interactive glTF assets. nrglTF reads a glTF file's
[`KHR_interactivity`](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_interactivity)
behavior graph, so that the same file can be played in any engine that links this library.

It is a self-contained package: C++23 inside, a plain C interface outside
([`include/nrgltf/nrgltf.h`](include/nrgltf/nrgltf.h)), and no dependency on a renderer.

## Status

Early. This version loads `.gltf` and `.glb` files, validates the default interactivity graph by
the rules of the specification and runs it: events, variables, flow control, delays,
interpolation and the math and type operations. Of the glTF Object Model it knows the nodes
(transforms, hierarchy, mesh, camera and skin) and plays the animations that move them;
cameras, lights and materials are not there yet.

| | |
|---|---|
| Reading and validating graphs | Done. Checked against every asset of [glTF-Test-Assets-Interactivity](https://github.com/KhronosGroup/glTF-Test-Assets-Interactivity): all valid graphs are accepted and all invalid ones are rejected. |
| Running graphs | Core operations run. 151 of the 158 indexed test assets pass by their own pass and fail events (978 of 1135 sub-tests). The 7 that fail are listed in [`tests/known_failures.txt`](tests/known_failures.txt); each needs scene data from the next row. The assets that need simulated hover and select, or two files at once, are not run yet. |
| Scene data (object model pointers, animation) | Node transforms, matrices, hierarchy and mesh, camera and skin references. Animations of node translation, rotation and scale play, with `animation/start`, `stop` and `stopAt`; their data is read from the `.glb`, from `data:` URIs and from files beside the asset. Cameras, lights, materials, morph target weights, sparse accessors and `KHR_animation_pointer` are not started. |
| Sending events into a graph from the host | Not started |
| `NRG_interactivity_*` extensions (input, UI, scene) | Read as declared operations; not run |
| WebAssembly build | Not started |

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

        /* where the graph has left node 0 */
        double translation[3], rotation[4], scale[3];
        nrgltf_runtime_get_scene_node_transform(runtime, 0, translation, rotation, scale);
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

## The operation table

`src/operations.inc` lists every operation with its sockets and accepted types. It is generated
from the operation catalogue of the Khronos authoring tool:

```sh
python3 tools/generate_operations.py path/to/glTF-InteractivityGraph-AuthoringTool/src/BasicBehaveEngine/generated/interactivitySchemas.ts > src/operations.inc
```

## License

Apache-2.0. See [LICENSE](LICENSE).
