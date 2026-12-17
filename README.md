# nrglTF

An engine-agnostic runtime for interactive glTF assets. nrglTF reads a glTF file's
[`KHR_interactivity`](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_interactivity)
behavior graph, so that the same file can be played in any engine that links this library.

It is a self-contained package: C++23 inside, a plain C interface outside
([`include/nrgltf/nrgltf.h`](include/nrgltf/nrgltf.h)), and no dependency on a renderer.

## Status

Early. This version loads `.gltf` and `.glb` files, reads the default interactivity graph and
validates it by the rules of the specification. It does not run graphs yet.

| | |
|---|---|
| Reading and validating graphs | Done. Checked against every asset of [glTF-Test-Assets-Interactivity](https://github.com/KhronosGroup/glTF-Test-Assets-Interactivity): all valid graphs are accepted and all invalid ones are rejected. |
| Running graphs | Not started |
| Scene data (nodes, animation, object model pointers) | Not started |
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

To run the conformance test as well, point the build at a checkout of the Khronos test assets:

```sh
git clone https://github.com/KhronosGroup/glTF-Test-Assets-Interactivity
cmake -S . -B build -DNRGLTF_CONFORMANCE_ASSETS_DIR=$PWD/glTF-Test-Assets-Interactivity
```

Pass `-DBUILD_SHARED_LIBS=ON` for a shared library. simdjson is linked into it, so it is a single file.

## Using it

```c
#include <nrgltf/nrgltf.h>

nrgltf_asset* asset = NULL;
if (nrgltf_asset_load_file("scene.glb", &asset) == NRGLTF_SUCCESS) {
    if (nrgltf_asset_interactivity_status(asset) == NRGLTF_INTERACTIVITY_REJECTED) {
        printf("graph rejected: %s\n", nrgltf_asset_interactivity_error(asset));
    }
    printf("%zu nodes\n", nrgltf_graph_node_count(asset));
    nrgltf_asset_destroy(asset);
}
```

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
