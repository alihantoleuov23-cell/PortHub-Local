// M2: Windows x64 structured exception handling for the translated GameAssembly.dll.
// Own implementation from Microsoft's documented x64 unwind format (.pdata / UNWIND_INFO);
// no Wine code. Handlers (MSVC __CxxFrameHandler4 etc.) are x86 code run through Box64.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bx.h"

typedef uint64_t u64; typedef uint32_t u32; typedef uint16_t u16; typedef uint8_t u8;
typedef struct { u32 begin, end, info; } rf_t;

static u8* B; static size_t BSZ; static rf_t* PD; static u32 NPD;
int seh_trace;
int seh_raise_count;

void seh_set_image(pe_image_t* img)
{
    B = img->base; BSZ = img->size;
    PD = (rf_t*)(B + img->pdata_rva); NPD = img->pdata_size / sizeof(rf_t);
    seh_trace = getenv("M2_TRACE_SEH") != NULL;
}

#define CTXSZ 0x4D0
#define R(c, i) (*(u64*)((u8*)(c) + 0x78 + 8 * (i)))
#define RSP_(c) R(c, 4)
#define RIP_(c) (*(u64*)((u8*)(c) + 0xF8))
#define XMM_(c, i) ((u8*)(c) + 0x1A0 + 16 * (i))

#define EXC_NONCONTINUABLE 0x01
#define EXC_UNWINDING 0x02
#define EXC_EXIT_UNWIND 0x04
#define EXC_TARGET_UNWIND 0x20
#define EXC_COLLIDED 0x40
#define STATUS_UNWIND 0xC0000027u
#define STATUS_UNWIND_CONSOLIDATE 0x80000029u

typedef struct { u32 code, flags; u64 record, address; u32 nparams, pad; u64 info[15]; } exrec_t;
typedef struct { u64 control_pc, image_base, function_entry, establisher_frame, target_ip, context_record,
                 language_handler, handler_data, history_table; u32 scope_index, fill0; } dispctx_t;

static int in_image(u64 pc) { return pc >= (u64)B && pc < (u64)B + BSZ; }
static rf_t* lookup(u64 pc)
{
    if (!in_image(pc)) return NULL;
    u32 rva = (u32)(pc - (u64)B);
    u32 lo = 0, hi = NPD;
    while (lo < hi)
    {
        u32 mid = (lo + hi) / 2;
        if (rva < PD[mid].begin) hi = mid;
        else if (rva >= PD[mid].end) lo = mid + 1;
        else return &PD[mid];
    }
    return NULL;
}

static int code_slots(u8 op, u8 info)
{
    switch (op)
    {
    case 1: return info ? 3 : 2;
    case 4: case 6: case 8: return 2;
    case 5: case 7: case 9: return 3;
    default: return 1;
    }
}

// pc inside an epilog? then finish it on ctx and return 1
static int try_epilog(u64 pc, rf_t* fe, u8* ui, u8* ctx)
{
    u8* p = (u8*)pc;
    u8 freg = ui[3] & 15, foff = ui[3] >> 4;
    u64 rsp = RSP_(ctx);
    // optional stack deallocation
    if ((p[0] == 0x48) && p[1] == 0x83 && p[2] == 0xC4) { rsp += (int8_t)p[3]; p += 4; }
    else if ((p[0] == 0x48) && p[1] == 0x81 && p[2] == 0xC4) { rsp += *(int32_t*)(p + 3); p += 7; }
    else if ((p[0] & 0xFE) == 0x48 && p[1] == 0x8D && (p[2] & 0x38) == 0x20)
    {
        u8 mod = p[2] >> 6, rm = (p[2] & 7) | ((p[0] & 1) << 3);
        if (!freg || rm != freg) return 0;
        u64 base = R(ctx, rm);
        if (mod == 1) { rsp = base + (int8_t)p[3]; p += 4; }
        else if (mod == 2) { rsp = base + *(int32_t*)(p + 3); p += 7; }
        else return 0;
    }
    (void)foff;
    // pops, then a return or tail jump; verify before applying
    u8* q = p; int npop = 0; u8 regs[16];
    for (;;)
    {
        if (q[0] >= 0x58 && q[0] <= 0x5F) { regs[npop++] = q[0] - 0x58; q += 1; }
        else if (q[0] == 0x41 && q[1] >= 0x58 && q[1] <= 0x5F) { regs[npop++] = 8 + q[1] - 0x58; q += 2; }
        else break;
        if (npop >= 16) return 0;
    }
    int ok = 0;
    u64 fbeg = (u64)B + fe->begin, fend = (u64)B + fe->end;
    if (q[0] == 0xC3 || (q[0] == 0xF3 && q[1] == 0xC3) || q[0] == 0xC2) ok = 1;
    else if (q[0] == 0xE9) { u64 t = (u64)q + 5 + *(int32_t*)(q + 1); ok = t < fbeg || t >= fend; }
    else if (q[0] == 0xEB) { u64 t = (u64)q + 2 + (int8_t)q[1]; ok = t < fbeg || t >= fend; }
    else if (q[0] == 0xFF && q[1] == 0x25) ok = 1;
    else if (q[0] == 0x48 && q[1] == 0xFF && (q[2] & 0x38) == 0x20) ok = 1;
    if (!ok) return 0;
    for (int i = 0; i < npop; i++) { R(ctx, regs[i]) = *(u64*)rsp; rsp += 8; }
    RIP_(ctx) = *(u64*)rsp;
    RSP_(ctx) = rsp + 8;
    return 1;
}

// RtlVirtualUnwind: unwind one frame of ctx in place; returns the handler for `type` (1 = exception,
// 2 = unwind) or 0, and sets *frame (establisher frame) and *data (language-specific data).
static u64 vunwind(u32 type, u64 base, u64 pc, rf_t* fe, u8* ctx, u64* data, u64* frame)
{
    u8* ui = (u8*)base + fe->info;
    u32 off = (u32)(pc - (base + fe->begin));
    u8 prolog = ui[1];
    *data = 0;
    *frame = RSP_(ctx);
    if (off >= prolog && try_epilog(pc, fe, ui, ctx)) return 0;

    int primary = 1, machframe = 0, frame_set = 0;
    u8 freg0 = 0, foff0 = 0;
    for (;;)
    {
        u8 flags = ui[0] >> 3, cnt = ui[2], freg = ui[3] & 15, foff = ui[3] >> 4;
        u16* codes = (u16*)(ui + 4);
        if (freg && !frame_set)
        {
            // frame register is valid once its SET_FPREG has run (always true past the prolog or in a chained parent)
            int setfp_done = 1;
            if (primary && off < prolog)
                for (int k = 0; k < cnt; k += code_slots(codes[k] >> 8 & 15, codes[k] >> 12))
                    if ((codes[k] >> 8 & 15) == 3 && (codes[k] & 0xFF) > off) setfp_done = 0;
            if (setfp_done) { *frame = R(ctx, freg) - foff * 16u; frame_set = 1; freg0 = freg; foff0 = foff; }
        }
        for (int k = 0; k < cnt;)
        {
            u8 co = codes[k] & 0xFF, op = codes[k] >> 8 & 15, inf = codes[k] >> 12;
            int n = code_slots(op, inf);
            if (primary && co > off) { k += n; continue; }
            switch (op)
            {
            case 0: R(ctx, inf) = *(u64*)RSP_(ctx); RSP_(ctx) += 8; break;
            case 1: RSP_(ctx) += inf ? *(u32*)&codes[k + 1] : codes[k + 1] * 8u; break;
            case 2: RSP_(ctx) += inf * 8u + 8; break;
            case 3: RSP_(ctx) = R(ctx, freg ? freg : freg0) - (freg ? foff : foff0) * 16u; break;
            case 4: R(ctx, inf) = *(u64*)(*frame + codes[k + 1] * 8u); break;
            case 5: R(ctx, inf) = *(u64*)(*frame + *(u32*)&codes[k + 1]); break;
            case 6: case 7: break;     // v2 epilog marker / legacy 64-bit xmm save
            case 8: memcpy(XMM_(ctx, inf), (void*)(*frame + codes[k + 1] * 16u), 16); break;
            case 9: memcpy(XMM_(ctx, inf), (void*)(*frame + *(u32*)&codes[k + 1]), 16); break;
            case 10:
            {
                u64 s = RSP_(ctx) + (inf ? 8 : 0);
                RIP_(ctx) = *(u64*)s; RSP_(ctx) = *(u64*)(s + 24); machframe = 1;
                break;
            }
            default: fprintf(stderr, "[seh] unknown unwind op %d at %p\n", op, (void*)pc); abort();
            }
            k += n;
        }
        u8* tail = (u8*)&codes[(cnt + 1) & ~1];
        if (flags & 4) { rf_t* ch = (rf_t*)tail; ui = (u8*)base + ch->info; primary = 0; continue; }
        if (!machframe) { RIP_(ctx) = *(u64*)RSP_(ctx); RSP_(ctx) += 8; }
        if ((flags & type) && !(primary && off < prolog))
        {
            *data = (u64)(tail + 4);
            return base + *(u32*)tail;
        }
        return 0;
    }
}

// step ctx one frame outward without handlers; 0 = cannot continue
static int step_plain(u8* ctx)
{
    u64 pc = RIP_(ctx);
    if (pc == bx_exit_bridge())
    {
        const void* parent = bx_level_parent(RSP_(ctx));
        if (!parent) return 0;
        memcpy(ctx, parent, CTXSZ);
        return 1;
    }
    if (!in_image(pc)) return 0;
    rf_t* fe = lookup(pc);
    if (!fe) { RIP_(ctx) = *(u64*)RSP_(ctx); RSP_(ctx) += 8; return 1; }
    u64 d, f; vunwind(0, (u64)B, pc, fe, ctx, &d, &f);
    return 1;
}

static void dump_unhandled(exrec_t* rec, u8* ctx, const char* why)
{
    fprintf(stderr, "[seh] UNHANDLED exception 0x%08x at %p (%s)\n", rec->code, (void*)rec->address, why);
    if (rec->code == 0xE06D7363 && rec->nparams >= 4)
    {
        // C++ throw: ThrowInfo -> CatchableTypeArray -> first CatchableType -> TypeDescriptor name
        u64 ib = rec->info[3]; u8* ti = (u8*)rec->info[2];
        if (ti && ib)
        {
            u8* cta = (u8*)ib + *(u32*)(ti + 12);
            u8* ct = (u8*)ib + *(u32*)(cta + 4);
            const char* name = (const char*)ib + *(u32*)(ct + 4) + 16;
            fprintf(stderr, "      C++ type %s\n", name);
        }
    }
    u8 c[CTXSZ]; memcpy(c, ctx, CTXSZ);
    for (int i = 0; i < 24; i++)
    {
        fprintf(stderr, "      #%d %p%s\n", i, (void*)RIP_(c), in_image(RIP_(c)) ? "" : " (outside GameAssembly)");
        if (!step_plain(c)) break;
    }
}

// phase 1: search for a handler. Returns 1 if a handler said "continue execution".
static int dispatch(exrec_t* rec, u8* raise_ctx)
{
    u8 cur[CTXSZ], nxt[CTXSZ];
    memcpy(cur, raise_ctx, CTXSZ);
    for (int depth = 0; depth < 4096; depth++)
    {
        u64 pc = RIP_(cur);
        if (pc == bx_exit_bridge())
        {
            const void* parent = bx_level_parent(RSP_(cur));
            if (!parent) { dump_unhandled(rec, raise_ctx, "reached a native caller"); return 0; }
            memcpy(cur, parent, CTXSZ);
            continue;
        }
        if (!in_image(pc)) { dump_unhandled(rec, raise_ctx, "frame outside GameAssembly"); return 0; }
        rf_t* fe = lookup(pc);
        if (!fe) { RIP_(cur) = *(u64*)RSP_(cur); RSP_(cur) += 8; continue; }
        memcpy(nxt, cur, CTXSZ);
        u64 data, frame;
        u64 handler = vunwind(1, (u64)B, pc, fe, nxt, &data, &frame);
        if (handler)
        {
            dispctx_t dc = {pc, (u64)B, (u64)fe, frame, 0, (u64)cur, handler, data, 0, 0, 0};
            if (seh_trace) fprintf(stderr, "[seh] dispatch 0x%x: frame %p pc %p handler %p\n", rec->code, (void*)frame, (void*)pc, (void*)handler);
            u32 r = (u32)bx_call_ctx(raise_ctx, (void*)handler, 4, (u64)rec, frame, (u64)raise_ctx, (u64)&dc);
            if (r == 0)
            {
                if (rec->flags & EXC_NONCONTINUABLE) { dump_unhandled(rec, raise_ctx, "continue on noncontinuable"); abort(); }
                return 1;
            }
            if (r != 1) fprintf(stderr, "[seh] handler returned disposition %u (nested/collided), continuing search\n", r);
        }
        memcpy(cur, nxt, CTXSZ);
    }
    dump_unhandled(rec, raise_ctx, "too many frames");
    return 0;
}

static u64 RaiseException_(u64 code, u64 flags, u64 n, u64 args)
{
    if ((u32)code == 0x406D1388) return 0;   // MSVC SetThreadName
    seh_raise_count++;
    u8 ctx[CTXSZ]; bx_capture(ctx);
    exrec_t rec; memset(&rec, 0, sizeof rec);
    rec.code = (u32)code; rec.flags = (u32)flags & EXC_NONCONTINUABLE; rec.address = RIP_(ctx);
    rec.nparams = (u32)n > 15 ? 15 : (u32)n;
    if (args) memcpy(rec.info, (void*)args, rec.nparams * 8);
    if (seh_trace) fprintf(stderr, "[seh] RaiseException 0x%08x from %p\n", rec.code, (void*)rec.address);
    if (dispatch(&rec, ctx)) return 0;
    fflush(NULL);
    abort();
}

// phase 2
static u64 RtlUnwindEx_(u64 target_frame, u64 target_ip, u64 recp, u64 retval, u64 ctxrec, u64 hist)
{
    u8 cur[CTXSZ], nxt[CTXSZ];
    bx_capture(cur);
    exrec_t local; exrec_t* rec = (exrec_t*)recp;
    if (!rec) { memset(&local, 0, sizeof local); local.code = STATUS_UNWIND; local.address = RIP_(cur); rec = &local; }
    rec->flags |= EXC_UNWINDING;
    if (!target_frame) rec->flags |= EXC_EXIT_UNWIND;
    if (seh_trace) fprintf(stderr, "[seh] RtlUnwindEx to frame %p ip %p (code 0x%x)\n", (void*)target_frame, (void*)target_ip, rec->code);
    for (int depth = 0;; depth++)
    {
        if (depth > 4096) { fprintf(stderr, "[seh] unwind ran away\n"); abort(); }
        u64 pc = RIP_(cur);
        if (pc == bx_exit_bridge())
        {
            const void* parent = bx_level_parent(RSP_(cur));
            if (!parent) { fprintf(stderr, "[seh] unwind hit a native caller before frame %p\n", (void*)target_frame); abort(); }
            memcpy(cur, parent, CTXSZ);
            continue;
        }
        if (!in_image(pc)) { fprintf(stderr, "[seh] unwind left GameAssembly at %p\n", (void*)pc); abort(); }
        rf_t* fe = lookup(pc);
        if (!fe) { RIP_(cur) = *(u64*)RSP_(cur); RSP_(cur) += 8; continue; }
        memcpy(nxt, cur, CTXSZ);
        u64 data, frame;
        u64 handler = vunwind(2, (u64)B, pc, fe, nxt, &data, &frame);
        if (target_frame && frame > target_frame) { fprintf(stderr, "[seh] unwind passed target frame %p (at %p)\n", (void*)target_frame, (void*)frame); abort(); }
        if (handler)
        {
            if (frame == target_frame) rec->flags |= EXC_TARGET_UNWIND;
            dispctx_t dc = {pc, (u64)B, (u64)fe, frame, target_ip, (u64)cur, handler, data, hist, 0, 0};
            if (seh_trace) fprintf(stderr, "[seh]   unwind frame %p pc %p handler %p%s\n", (void*)frame, (void*)pc, (void*)handler, frame == target_frame ? " (target)" : "");
            u32 r = (u32)bx_call_ctx(cur, (void*)handler, 4, (u64)rec, frame, (u64)cur, (u64)&dc);
            if (r != 1) fprintf(stderr, "[seh] unwind handler returned %u\n", r);
            rec->flags &= ~(EXC_TARGET_UNWIND | EXC_COLLIDED);
        }
        if (frame == target_frame) break;
        memcpy(cur, nxt, CTXSZ);
    }
    R(cur, 0) = retval;
    if (rec->code == STATUS_UNWIND_CONSOLIDATE && rec->nparams >= 1)
    {
        // catch block: the CRT callback runs the catch funclet on the current (deep) stack and
        // returns the continuation address in the target frame
        u64 cont = bx_call_ctx(cur, (void*)rec->info[0], 1, (u64)rec);
        RIP_(cur) = cont;
        if (seh_trace) fprintf(stderr, "[seh] catch done, continue at %p rsp %p\n", (void*)cont, (void*)RSP_(cur));
    }
    else RIP_(cur) = target_ip;
    bx_resume(cur);
}
static u64 RtlUnwind_(u64 target_frame, u64 target_ip, u64 rec, u64 retval) { return RtlUnwindEx_(target_frame, target_ip, rec, retval, 0, 0); }

static u64 RtlVirtualUnwind_(u64 type, u64 base, u64 pc, u64 fe, u64 ctx, u64 datap, u64 framep, u64 ptrs)
{
    u64 d = 0, f = 0;
    u64 h = vunwind((u32)type, base, pc, (rf_t*)fe, (u8*)ctx, &d, &f);
    if (datap) *(u64*)datap = d;
    if (framep) *(u64*)framep = f;
    return h;
}
static u64 RtlLookupFunctionEntry_(u64 pc, u64 basep, u64 hist)
{
    rf_t* fe = lookup(pc);
    if (basep) *(u64*)basep = fe ? (u64)B : 0;
    return (u64)fe;
}
static u64 RtlCaptureContext_(u64 ctx) { bx_capture((void*)ctx); return 0; }
static u64 RtlCaptureStackBackTrace_(u64 skip, u64 n, u64 out, u64 hash)
{
    u8 c[CTXSZ]; bx_capture(c);
    u32 got = 0;
    for (u32 i = 0; got < (u32)n && i < 256; i++)
    {
        if (i >= (u32)skip) ((u64*)out)[got++] = RIP_(c);
        if (!step_plain(c)) break;
    }
    if (hash) *(u32*)hash = 0;
    return got;
}

#define S(name) {"KERNEL32.dll", #name, (void*)name##_, 0}
bx_import_t shim_seh_table[] = {
    S(RaiseException), S(RtlUnwindEx), S(RtlUnwind), S(RtlVirtualUnwind), S(RtlLookupFunctionEntry),
    S(RtlCaptureContext), S(RtlCaptureStackBackTrace),
    {NULL, NULL, NULL, 0}
};
