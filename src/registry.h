#pragma once
/**
 * registry.h - load patch records from JSON files in a registry directory
 *
 * Each JSON file is one schema-1 record keyed by image_sha256. The loader
 * builds a heap-allocated array of build_info whose string fields point into
 * a bump arena owned by the returned handle; freeing the handle frees every
 * string and the array in one shot.
 *
 * On failure every allocation is released and `*err` (optional) holds a
 * short wide-char message naming the file and what went wrong.
 */

#include <stddef.h>
#include <stdbool.h>
#include <wchar.h>

#include "patch_table.h"

typedef struct registry {
    build_info* builds;         // array, borrowed by the caller for reads
    size_t      count;
    void*       arena;          // opaque, owns every char* above
    size_t      arena_used;
    size_t      arena_cap;
} registry;

/* The only record schema this loader reads. A record that declares anything
 * else is rejected, never reinterpreted. */
#define REGISTRY_SCHEMA_VERSION 1

/* Called once per skipped record, with a message naming the file and the
 * reason. Optional: pass NULL to stay silent. */
typedef void (*registry_warn_fn)(const wchar_t* message, void* user);

/* Loads every <dir>\*.json into `*out`. Returns true on success. On false
 * `out` is left zeroed and `err` (if non-NULL) carries a message.
 *
 * A record that cannot be read, does not parse, declares another schema, or
 * repeats an image_sha256 already loaded is skipped and reported through
 * `warn`; the other records still load. The load fails when no usable record
 * remains, or when memory runs out. Strings a skipped record already put in
 * the arena stay there until the registry is freed. */
bool registry_load(const wchar_t* dir, registry* out,
                   wchar_t* err, size_t err_cch,
                   registry_warn_fn warn, void* warn_user);

/* Frees everything `registry_load` allocated. Safe on a zeroed registry. */
void registry_free(registry* reg);
