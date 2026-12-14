// Minimal Objective-C runtime for the Hades II Mach-O loader (milestone M1).
#pragma once
#include <stdint.h>
#include <stddef.h>

typedef struct objc_cls Cls;
typedef void *id;
typedef const char *SEL;
typedef void *IMP;

// Apple arm64 class layout (objc4 objc_class): isa, superclass, cache (bucket ptr), vtable/mask, data.
struct objc_cls { Cls *isa; Cls *super; void *cache; void *vtable; uintptr_t data; };

// Every object we allocate has a 16-byte hidden prefix: an "ext" pointer used by stand-in classes for their
// own state (so game subclasses keep the instance bytes from offset 8 up), and a reserved word.
struct objhdr { void *ext; uintptr_t rsv; };
#define HDR(o) ((struct objhdr *)((char *)(o) - sizeof(struct objhdr)))

typedef struct { double x, y; } NSPoint;
typedef struct { double w, h; } NSSize;
typedef struct { double x, y, w, h; } NSRect;
typedef struct { unsigned long loc, len; } NSRange;

SEL sel_intern(const char *s);
Cls *m0_objc_class(const char *name);          // stand-in or game class by name (creates a stand-in if unknown)
Cls *m0_objc_metaclass(const char *name);
Cls *m0_objc_find(const char *name);           // NULL if unknown
Cls *m0_objc_define(const char *name, const char *super, size_t isize);
void m0_objc_addm(Cls *c, const char *sel, void *imp);   // instance method
void m0_objc_addc(Cls *c, const char *sel, void *imp);   // class method
void m0_objc_bag(Cls *c);
uint64_t m0_bagv(id o, const char *key, uint64_t def);   // stored property (bag classes), def if unset
void m0_bagset(id o, const char *key, uint64_t v);
void *m0_block_copy(const void *b);
void m0_block_release(const void *b);
int m0_screen_w(void);
int m0_screen_h(void);
void m0_mtl_init(void);
void *m0_mtl_data(const char *sym);
extern const struct m0_shim m0_mtl_shims[];
void m0_objc_set_dealloc(Cls *c, void (*fn)(id));   // reference-count objects of exactly this class; fn runs at the last release
id m0_rc_retain(id o); void m0_rc_release(id o);
id m0_autorelease(id o); void *m0_pool_push(void); void m0_pool_pop(void *mark); void m0_obj_free(id o);                       // unknown setX:/x on this class (and subclasses) store/load a property
id m0_alloc(Cls *c);
Cls *m0_isa(id o);
const char *m0_cls_name(Cls *c);
int m0_responds(id o, SEL s);
IMP m0_lookup(id self, SEL sel);
extern id d_objc_msgSend(id, SEL, ...);
#define MSG(T, o, s, ...) ((T (*)(id, SEL, ...))d_objc_msgSend)((o), sel_intern(s), ##__VA_ARGS__)

// Foundation stand-ins (found.c)
void m0_found_init(void);
id m0_str(const char *s);                      // new NSString (copies)
id m0_str_nocopy(const char *s);
const char *m0_cstr(id s);                      // UTF-8 of an NSString (constant or ours); NULL for nil
id m0_num_i(long long v);
id m0_arr_new(void);
void m0_arr_add(id a, id o);
id m0_dict_new(void);
void m0_dict_set(id d, id k, id v);
id m0_dict_get(id d, id k);
const char *m0_describe_obj(id o, char *buf, size_t n);
void *m0_found_data(const char *sym);          // Foundation/CF/AppKit data symbols we provide (NSApp, kCFBooleanTrue...)
extern const struct m0_shim m0_found_shims[];
