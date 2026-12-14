#pragma once
#include <stdint.h>
#include <stddef.h>

extern uint8_t *m0_base;
extern uint64_t m0_text_vm;

void m0_imports_init(void);
void m0_imports_report(void);
void *m0_resolve(const char *lib, const char *sym, int lazy, int weak_import);
void *m0_resolve_weak(const char *sym);
const char *m0_import_block_name(uint64_t addr);
void m0_describe(const char *what, uint64_t addr);
void m0_objc_image(void);
int m0_dylib_load(const char *name);
void *m0_dylib_sym(const char *lib, const char *sym);
const char *m0_dylib_describe(uint64_t a, uint64_t *off, const char **lib);

struct m0_shim { const char *name; void *addr; };
// controller + touch state, written by the Android host (host.c), read by the SDL stand-ins (sdl.c)
struct m0_pad { uint32_t buttons, latched; int16_t axis[6]; int connected; int touch_x, touch_y, touch_down; };
extern struct m0_pad m0_pad;
extern const struct m0_shim m0_sdl_shims[];
extern const struct m0_shim m0_dsys_shims[];   // libSystem / libc++ stand-ins (dsys.c), NULL-terminated
