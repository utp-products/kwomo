/* The socket kWomo's sound modules plug into. Plain C, so a module can be written in any language that can build a
 * shared library with C functions. kWomo is MIT, and so is this file: a module may have any licence it likes.
 *
 * A module exports one function, kwomo_module(), which returns a description of itself that stays put. kWomo looks for
 * modules at start, in the "modules" folder beside the program, in <prefix>/lib/kwomo/modules, and in "modules" in its own
 * settings folder. A module runs inside kWomo: if it crashes, so does the player.
 *
 * Things are only ever added at the end of these structs. `size` says how much of one the module was built with, so an
 * old module keeps working in a new kWomo. KWOMO_MODULE_API goes up only if that promise has to be broken.
 */
#ifndef KWOMO_MODULE_H
#define KWOMO_MODULE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KWOMO_MODULE_API 1

#if defined(_WIN32)
#define KWOMO_EXPORT __declspec(dllexport)
#else
#define KWOMO_EXPORT __attribute__((visibility("default")))
#endif

typedef struct kwomo_format {
    char name[16];                 /* "AAC": shown on the display */
    int32_t rate;                  /* Hz */
    int32_t channels;              /* 1 to 8, in the order FL FR FC LFE BL BR SL SR */
    int32_t bits;                  /* 16, 24..., or 0 where it means nothing */
    uint64_t frames;               /* how long it is, one frame being one sample for every channel. 0 if unknown */
} kwomo_format;

typedef struct kwomo_tags {        /* UTF-8, cut to fit, always ending in a zero */
    char title[512], artist[512], album[512];
} kwomo_tags;

/* Turns files into sound. kWomo plays MP3, FLAC and WAV itself and asks modules about everything else.
 * Different files may be open on different threads at once; one file is only ever used by one thread at a time. */
typedef struct kwomo_decoder {
    size_t size;                   /* sizeof(kwomo_decoder) */
    const char *extensions;        /* the ones to look for in a folder, lower case: "m4a;ogg" */

    /* NULL if it can't, with a short plain reason in `why`, such as "the file is damaged". `path` is UTF-8. */
    void *(*open)(const char *path, kwomo_format *format, char *why, size_t why_size);
    /* Fills up to `frames` frames of interleaved floats, -1 to 1. Returns how many; 0 is the end. */
    uint64_t (*read)(void *file, float *out, uint64_t frames);
    /* The next read starts at exactly this frame. Returns 0 if it can't. */
    int (*seek)(void *file, uint64_t frame);
    int (*kbps)(void *file);       /* right now, or 0. May be NULL */
    void (*close)(void *file);
    /* Fills in what the file says about itself. Returns 0 if it says nothing. May be NULL */
    int (*tags)(const char *path, kwomo_tags *tags);
} kwomo_decoder;

typedef struct kwomo_module_info {
    size_t size;                   /* sizeof(kwomo_module_info) */
    uint32_t api;                  /* KWOMO_MODULE_API */
    const char *name;              /* "FFmpeg" */
    const char *about;             /* one line: "Plays M4A, Ogg and more" */
    const kwomo_decoder *decoder;  /* or NULL */
} kwomo_module_info;

KWOMO_EXPORT const kwomo_module_info *kwomo_module(void);

#ifdef __cplusplus
}
#endif
#endif
