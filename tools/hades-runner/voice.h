#pragma once
#include <string.h>

// FMOD_VECTOR and FMOD_3D_ATTRIBUTES in the Android C API.
typedef struct { float x, y, z; } voice_vector;
typedef struct { voice_vector position, velocity, forward, up; } voice_attributes;
typedef struct {
    int (*is_3d)(void *, int *);
    int (*path)(void *, char *, int, int *);
    int (*listener)(void *, int, voice_attributes *, voice_vector *);
    int (*set)(void *, const voice_attributes *);
} voice_api;

// Dialogue shares spatial templates with NPC chatter but has no world source.
// Start at the listener so the map origin cannot silence a conversation.
// Only do this at creation. Subsequent game positions take precedence.
static inline void position_voice(const voice_api *api, void *system, void *description, void *instance)
{
    if (!system || !api->is_3d || !api->path || !api->listener || !api->set) return;
    int spatial = 0;
    char path[256];
    voice_attributes listener;
    static const char prefix[] = "event:/VO/";
    if (api->is_3d(description, &spatial) || !spatial ||
        api->path(description, path, sizeof path, NULL) || strncmp(path, prefix, sizeof prefix - 1) ||
        api->listener(system, 0, &listener, NULL)) return;
    listener.velocity = (voice_vector){0};
    api->set(instance, &listener);
}
