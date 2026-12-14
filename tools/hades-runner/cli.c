#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../unity-runner/il2cpp/src/bx.h"
#include "voice.h"

static int spatial(void *description, int *out)
{
    *out = *(int *)description;
    return 0;
}
static const char *test_path;
static int path(void *description, char *out, int capacity, int *length)
{
    return snprintf(out, capacity, "%s", test_path) >= capacity;
}
static int listener(void *system, int index, voice_attributes *out, voice_vector *attenuation)
{
    *out = *(voice_attributes *)system;
    return index;
}
static int position(void *instance, const voice_attributes *value)
{
    *(voice_attributes *)instance = *value;
    return 0;
}
static int test_voice(void)
{
    voice_api api = {spatial, path, listener, position};
    voice_attributes camera = {{3155, 500, -4357}, {1, 2, 3}, {0, 0, 1}, {0, 1, 0}};
    voice_attributes event = {0};
    int is_3d = 1;
    test_path = "event:/VO/NPCs/Hypnos Template";
    position_voice(&api, &camera, &is_3d, &event);
    if (event.position.z != -4357 || event.velocity.x != 0 || event.up.y != 1) return 1;
    event.position.z = 42;
    is_3d = 0;
    position_voice(&api, &camera, &is_3d, &event);
    if (event.position.z != 42) return 1;
    is_3d = 1;
    test_path = "event:/SFX/Room";
    position_voice(&api, &camera, &is_3d, &event);
    if (event.position.z != 42) return 1;
    puts("Hades spatial dialogue defaults passed");
    return 0;
}

int hades_probe(int argc, char **argv);
int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--test-imports")) {
        // Follow the same linked lookup and binding path as the PE loader.
        bx_import_t *im = shim_lookup("msvcp140.dll", "_FInf");
        if (!im || !im->fn || bx_import_bridge(im) != im->fn) return 1;
        uint32_t bits;
        memcpy(&bits, im->fn, sizeof bits);
        if (bits != 0x7f800000u) return 1;
        puts("Hades collision constant bound as positive infinity");
        return test_voice();
    }
    return hades_probe(argc, argv);
}
