#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
/* Voice and music have different latency/end-of-stream contracts. */
static inline bool pet_nes_audio_needs_rebuffer(const char *session, size_t buffered, bool ended) {
    return !ended && buffered == 0 && session && strcmp(session, "nes-page") == 0;
}

static inline size_t pet_nes_audio_drain_count(size_t available, size_t capacity) {
    return available < capacity ? available : capacity;
}
