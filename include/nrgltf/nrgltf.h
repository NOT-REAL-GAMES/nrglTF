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
    NRGLTF_ERROR_OUT_OF_MEMORY = 4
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
