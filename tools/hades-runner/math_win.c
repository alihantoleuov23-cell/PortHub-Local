#include "shim.h"
#include <math.h>

// The default bx_import_bridge passes integer registers only. Windows scalar
// floating arguments occupy XMM0/XMM1 and the result goes back into XMM0.
#define UNARY(fn, type) static u64 wrap_##fn(void) { \
    uint8_t *regs = bx_emu_xmm(bx_current_emu()); \
    type x; memcpy(&x, regs, sizeof x); x = fn(x); memcpy(regs, &x, sizeof x); return 0; }
#define BINARY(fn, type) static u64 wrap_##fn(void) { \
    uint8_t *regs = bx_emu_xmm(bx_current_emu()); \
    type x, y; memcpy(&x, regs, sizeof x); memcpy(&y, regs + 16, sizeof y); \
    x = fn(x, y); memcpy(regs, &x, sizeof x); return 0; }
#define MATH_LIST(U,B) \
    U(tanf,float) U(ceil,double) B(atan2,double) U(atan,double) U(asin,double) \
    U(acos,double) U(atanf,float) U(floor,double) U(ceilf,float) U(cosf,float) \
    U(exp,double) U(log2,double) U(floorf,float) B(fmodf,float) B(fmod,double) \
    U(log,double) U(log10,double) U(log2f,float) U(round,double) B(powf,float) \
    U(sin,double) U(sinh,double) U(sqrt,double) U(tan,double) U(roundf,float) \
    U(tanh,double) U(sinf,float) B(fmax,double) U(sqrtf,float) B(atan2f,float) \
    B(pow,double) U(cosh,double) U(cos,double)
MATH_LIST(UNARY,BINARY)

#define ENTRY(fn, type) {"api-ms-win-crt-math-l1-1-0.dll", #fn, (void *)wrap_##fn, 0},
static u64 wrap_ldexp(u64 unused, int exponent)
{
    (void)unused;
    uint8_t *regs = bx_emu_xmm(bx_current_emu());
    double x;
    memcpy(&x, regs, sizeof x);
    x = ldexp(x, exponent);
    memcpy(regs, &x, sizeof x);
    return 0;
}
static int classify(double v)
{
    switch (fpclassify(v)) {
        case FP_INFINITE: return 1;
        case FP_NAN: return 2;
        case FP_ZERO: return 0;
        case FP_SUBNORMAL: return -2;
        default: return -1;
    }
}
static int wrap__fdtest(float *p) { return fpclassify(*p) == FP_SUBNORMAL ? -2 : classify(*p); }
static int wrap__dtest(double *p) { return classify(*p); }
bx_import_t hades_math[] = {
    MATH_LIST(ENTRY,ENTRY)
    ENTRY(ldexp,double) ENTRY(_fdtest,float) ENTRY(_dtest,double)
    {0}
};
