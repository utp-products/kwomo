/* A module in plain C, to prove the socket needs nothing more. Its files say BEEP and a length, and hold a ramp. */
#include "../include/kwomo_module.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct beep { uint64_t at, frames; };

static void *beep_open(const char *path, kwomo_format *f, char *why, size_t size) {
    unsigned long n = 0;
    struct beep *b;
    FILE *in = fopen(path, "rb");
    const int ok = in && fscanf(in, "BEEP %lu", &n) == 1;
    if (in) fclose(in);
    if (!ok) { snprintf(why, size, "it doesn't beep"); return NULL; }
    b = malloc(sizeof *b);
    if (!b) return NULL;
    b->at = 0;
    b->frames = n;
    strcpy(f->name, "BEEP");
    f->rate = 44100;
    f->channels = 1;
    f->bits = 8;
    f->frames = n;
    return b;
}
static uint64_t beep_read(void *p, float *out, uint64_t frames) {
    struct beep *b = p;
    uint64_t i;
    for (i = 0; i < frames && b->at < b->frames; ++i) out[i] = (float)(b->at++ % 1000) / 1000;
    return i;
}
static int beep_seek(void *p, uint64_t frame) {
    struct beep *b = p;
    b->at = frame < b->frames ? frame : b->frames;
    return 1;
}
static int beep_tags(const char *path, kwomo_tags *t) {
    if (!strstr(path, ".beep")) return 0;
    strcpy(t->title, "Beep");
    return 1;
}

static const kwomo_decoder decoder = {sizeof decoder, "beep", beep_open, beep_read, beep_seek, NULL, free, beep_tags};
static const kwomo_module_info info = {sizeof info, KWOMO_MODULE_API, "Beep", "For the tests", &decoder};
KWOMO_EXPORT const kwomo_module_info *kwomo_module(void) { return &info; }
