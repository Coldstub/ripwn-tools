#pragma once
/**
 * patch_table.h - type definitions for the hash-based build registry.
 *
 * The build data itself no longer lives here: records are JSON files in
 * `registry/<sha256>.json`, loaded at runtime by registry.c. These structs
 * describe what one parsed record looks like once in memory.
 *
 * Each site's `orig` is a signature long enough to identify the function at
 * its RVA; the engine compares it byte-for-byte before writing. `patch` must
 * not be longer than `orig`. See the schema notes at the top of any file
 * under registry/ for the on-disk format.
 */

#include <stdint.h>

/* which runs touch a site */
#define SITE_SET_DEFAULT 0x01   /* a bare run */
#define SITE_SET_ALL     0x02   /* --all */

#define PATCH_ORIG_MAX   128    /* bytes per site, in-memory cap */
#define PATCH_PATCH_MAX  16
#define PATCH_SITES_MAX  8

typedef struct patch_site {
    uint32_t    rva;
    uint8_t     sets;
    const char* name;
    const char* patch_asm;   /* what the replacement bytes disassemble to */
    const char* note;        /* how the site was established */
    const char* orig;        /* hex: the bytes in the file at the RVA */
    const char* patch;       /* hex: what is written over the start of them */
} patch_site;

typedef struct build_info {
    const char* sha256_hex;      /* of the whole file on disk, 64 chars */
    uint32_t    time_date_stamp; /* of the PE header, read again in memory */
    uint32_t    size_of_image;   /* same */
    const char* label;
    int         site_count;
    patch_site  sites[PATCH_SITES_MAX];
} build_info;
