/* Native frame-generation integration adapted from HSgod/ps5-fpsunlocker-gta6.
 * The fork's existing heap, LOD, weather and visual patch layouts remain unchanged.
 * Only the upstream FG context is relocated into unused heap-array reservation
 * space, with a runtime overlap guard. */
#define VO_REG_BUFS2_GOT_RVA       0xa3eaa28u
#define VO_SUBMIT_FLIP_GOT_RVA     0xa3eaa70u
#define VO_SET_FLIP_RATE_GOT_RVA   0xa3eaab8u
static const uint32_t AGC_GOT_RVAS[6] = {
    0xa3eb480u, 0xa3eb488u, 0xa3eb500u, 0xa3eb508u, 0xa3eb510u, 0xa3eb518u
};
#define TAA2U_EXEC_VTABLE_RVA      0x0a34c548u
#define PSSR_EXEC_VTABLE_RVA       0x0a34c4a8u
#define TAA2U_EXEC_RVA             0x062eae60u
#define PSSR_EXEC_RVA              0x062e6c60u
#define FG_RT_SYM_TRIES            800u
#define FG_RT_SYM_USEC             5000u
#define FG_RT_REL_TRIES            200u
#define FG_RT_REL_USEC             50000u
#define FG_RT_WAIT_TRIES           3000u
#define FG_RT_WAIT_USEC            20000u
#define FG_RT_CAVE_MAX_SIZE        0x0a00u /* end 0x8f6a000; fork weather cave starts 0x8f6a400 */

#ifndef HOST_TEST
static int region_clean_or_matches(const uint8_t *cur, const uint8_t *want, size_t len) {
    size_t i;
    int all_zero = 1, all_cc = 1;
    if (!memcmp(cur, want, len))
        return 1;
    for (i = 0; i < len; i++) {
        if (cur[i] != 0x00) all_zero = 0;
        if (cur[i] != 0xcc) all_cc = 0;
    }
    return (all_zero || all_cc) ? 0 : -1;
}

static int install_fg_runtime(uint32_t pid, uint64_t base, int *frozen, int *already) {
    struct fg_rt_syms syms;
    struct fg_rt_ctx zero_ctx;
    uint8_t cur_syms[sizeof(syms)];
    uint8_t blob[sizeof(FG_RUNTIME_BLOB)];
    uint8_t cur_blob[sizeof(FG_RUNTIME_BLOB)];
    uint32_t vo_h = 0, kern_h = 0;
    uint64_t cave_va = base + FG_RT_CAVE_RVA;
    uint64_t hook_reg = cave_va + FG_ENTRY_REG_BUFS2;
    uint64_t hook_flip = cave_va + FG_ENTRY_SUBMIT_FLIP;
    uint64_t cur_reg = 0, cur_flip = 0, rb = 0;
    unsigned tries;
    int unfreezed = 0, sym_st, blob_st, ctx_st;
    uint8_t cur_ctx[sizeof(zero_ctx)];

    /* The fork's weather cave begins at 0x8f6a400; stop before 0x8f6a000. */
    if (sizeof(FG_RUNTIME_BLOB) > FG_RT_CAVE_MAX_SIZE) {
        logmsg("WARN", "fg_rt: runtime blob %u B exceeds fork-safe cave limit %u B",
               (unsigned)sizeof(FG_RUNTIME_BLOB), FG_RT_CAVE_MAX_SIZE);
        return 0;
    }
    if (FG_RT_CTX_RVA < NEW_ARRAY_RVA ||
        (uint64_t)FG_RT_CTX_RVA + sizeof(zero_ctx) > NEW_ARRAY_END_RVA) {
        logmsg("WARN", "fg_rt: relocated context is outside the fork's reserved heap region");
        return 0;
    }
    if (g_heap_pages > HEAP_PAGES_ARRAY &&
        (uint64_t)NEW_ARRAY_RVA + (uint64_t)g_heap_pages * 8u > FG_RT_CTX_RVA) {
        logmsg("WARN", "fg_rt: heap page array would overlap the relocated frame-generation context");
        return 0;
    }

    memset(&zero_ctx, 0, sizeof(zero_ctx));
    memset(&syms, 0, sizeof(syms));
    syms.magic = FG_CTX_MAGIC;
    syms.flags = 15u; /* bit0: buf2, bit1: dma, bit2: 80Hz pace, bit3: RDNA2 CS blend */
    syms.base = base;
    syms.fn_taa2u_exec = base + TAA2U_EXEC_RVA;
    syms.fn_pssr_exec = base + PSSR_EXEC_RVA;

    for (tries = 0; tries < FG_RT_SYM_TRIES; tries++) {
        vo_h = 0;
        if (kernel_dynlib_handle((pid_t)pid, "libSceVideoOut.sprx", &vo_h) == 0 && vo_h != 0) {
            syms.fn_reg_bufs2 = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutRegisterBuffers2");
            syms.fn_submit_flip = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutSubmitFlip");
            syms.fn_get_flip_st = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutGetFlipStatus");
            syms.fn_set_flip_rate = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutSetFlipRate");
            if (syms.fn_reg_bufs2 && syms.fn_submit_flip &&
                !proc_read(pid, base + VO_REG_BUFS2_GOT_RVA, (uint8_t *)&cur_reg, 8) &&
                cur_reg != 0)
                break;
        }
        if (*frozen) {
            kill((pid_t)pid, SIGCONT);
            *frozen = 0;
            unfreezed = 1;
        }
        if (kill((pid_t)pid, 0) != 0)
            return 0;
        usleep(FG_RT_SYM_USEC);
    }

    if (!syms.fn_reg_bufs2 || !syms.fn_submit_flip) {
        logmsg("WARN", "fg_rt: libSceVideoOut symbols not ready");
        return 0;
    }
    if (unfreezed && kill((pid_t)pid, SIGSTOP) == 0)
        *frozen = 1;

    if (kernel_dynlib_handle((pid_t)pid, "libkernel.sprx", &kern_h) == 0 && kern_h != 0) {
        syms.fn_alloc_dmem = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelAllocateDirectMemory");
        syms.fn_map_dmem = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelMapDirectMemory");
        syms.fn_dmem_size = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelGetDirectMemorySize");
        syms.fn_proc_time_us = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelGetProcessTime");
    }
    {
        unsigned k;
        for (k = 0; k < 6; k++)
            proc_read(pid, base + AGC_GOT_RVAS[k], (uint8_t *)&syms.fn_agc[k], 8);
    }
    {
#include "fg_shader_blob.h"
        if (sizeof(FG_SHADER_BLOB) <= sizeof(syms.shader_code)) {
            syms.shader_size = (uint32_t)sizeof(FG_SHADER_BLOB);
            memcpy(syms.shader_code, FG_SHADER_BLOB, sizeof(FG_SHADER_BLOB));
            logmsg("OK", "fg_rt: loaded PS5 Oberon gfx1013 MCFG shader (%u B)",
                   (unsigned)syms.shader_size);
        }
    }
    if (kern_h) {
        syms.fn_pth_create = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "scePthreadCreate");
        syms.fn_usleep = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelUsleep");
        memcpy(syms.thr_name, "fg_pace", 8);
        logmsg("INFO", "fg_rt: pth_create=0x%llx usleep=0x%llx",
               (unsigned long long)syms.fn_pth_create, (unsigned long long)syms.fn_usleep);
    }
    logmsg("INFO", "fg_rt: syms alloc=0x%llx map=0x%llx dsz=0x%llx time=0x%llx blob=%u B",
           (unsigned long long)syms.fn_alloc_dmem, (unsigned long long)syms.fn_map_dmem,
           (unsigned long long)syms.fn_dmem_size, (unsigned long long)syms.fn_proc_time_us,
           (unsigned)sizeof(FG_RUNTIME_BLOB));

    if (proc_read(pid, base + FG_RT_SYMS_RVA, cur_syms, (uint32_t)sizeof(cur_syms))) {
        logmsg("WARN", "fg_rt: could not read RELRO padding at 0x%x", FG_RT_SYMS_RVA);
        return 0;
    }
    sym_st = region_clean_or_matches(cur_syms, (const uint8_t *)&syms, sizeof(syms));
    if (sym_st < 0) {
        logmsg("WARN", "fg_rt: RELRO padding at 0x%x is not clean", FG_RT_SYMS_RVA);
        return 0;
    }

    if (proc_read(pid, base + FG_RT_CTX_RVA, cur_ctx, (uint32_t)sizeof(cur_ctx))) {
        logmsg("WARN", "fg_rt: could not read fork-relocated context at 0x%x", FG_RT_CTX_RVA);
        return 0;
    }
    ctx_st = region_clean_or_matches(cur_ctx, (const uint8_t *)&zero_ctx, sizeof(zero_ctx));
    if (ctx_st < 0) {
        logmsg("WARN", "fg_rt: fork-relocated context at 0x%x is not clean", FG_RT_CTX_RVA);
        return 0;
    }

    memcpy(blob, FG_RUNTIME_BLOB, sizeof(blob));

    if (proc_read(pid, cave_va, cur_blob, (uint32_t)sizeof(cur_blob))) {
        logmsg("WARN", "fg_rt: could not read .text cave at 0x%x", FG_RT_CAVE_RVA);
        return 0;
    }
    blob_st = region_clean_or_matches(cur_blob, blob, sizeof(blob));
    if (blob_st < 0) {
        logmsg("WARN", "fg_rt: .text cave 0x%x is not clean", FG_RT_CAVE_RVA);
        return 0;
    }

    proc_read(pid, base + VO_SUBMIT_FLIP_GOT_RVA, (uint8_t *)&cur_flip, 8);
    if (cur_reg == hook_reg && cur_flip == hook_flip) {
        logmsg("OK", "fg_rt: already hooked at 0x%llx", (unsigned long long)cave_va);
        *already = 1;
        return 1;
    }

    if (sym_st == 0) {
        if (proc_write(pid, base + FG_RT_SYMS_RVA, (const uint8_t *)&syms, (uint32_t)sizeof(syms)) ||
            proc_read(pid, base + FG_RT_SYMS_RVA, cur_syms, (uint32_t)sizeof(cur_syms)) ||
            memcmp(cur_syms, &syms, sizeof(syms))) {
            logmsg("WARN", "fg_rt: RELRO syms write failed");
            return 0;
        }
    }
    if (ctx_st == 0 &&
        (proc_write(pid, base + FG_RT_CTX_RVA, (const uint8_t *)&zero_ctx, (uint32_t)sizeof(zero_ctx)) ||
         proc_read(pid, base + FG_RT_CTX_RVA, cur_ctx, (uint32_t)sizeof(cur_ctx)) ||
         memcmp(cur_ctx, &zero_ctx, sizeof(zero_ctx)))) {
        logmsg("WARN", "fg_rt: fork-relocated context initialization failed");
        return 0;
    }

    if (blob_st == 0) {
        if (proc_write(pid, cave_va, blob, (uint32_t)sizeof(blob)) ||
            proc_read(pid, cave_va, cur_blob, (uint32_t)sizeof(cur_blob)) ||
            memcmp(cur_blob, blob, sizeof(blob))) {
            logmsg("WARN", "fg_rt: blob write failed at 0x%x", FG_RT_CAVE_RVA);
            return 0;
        }
    }

    if (cur_reg == syms.fn_reg_bufs2) {
        if (proc_write(pid, base + VO_REG_BUFS2_GOT_RVA, (const uint8_t *)&hook_reg, 8) ||
            proc_read(pid, base + VO_REG_BUFS2_GOT_RVA, (uint8_t *)&rb, 8) || rb != hook_reg) {
            logmsg("WARN", "fg_rt: RegisterBuffers2 GOT hook failed");
            return 0;
        }
        logmsg("OK", "fg_rt: hooked RegisterBuffers2 -> 0x%llx", (unsigned long long)hook_reg);
    } else {
        logmsg("WARN", "fg_rt: RegisterBuffers2 GOT mismatch (0x%llx != 0x%llx)",
               (unsigned long long)cur_reg, (unsigned long long)syms.fn_reg_bufs2);
    }

    if (cur_flip == syms.fn_submit_flip) {
        if (proc_write(pid, base + VO_SUBMIT_FLIP_GOT_RVA, (const uint8_t *)&hook_flip, 8) ||
            proc_read(pid, base + VO_SUBMIT_FLIP_GOT_RVA, (uint8_t *)&rb, 8) || rb != hook_flip) {
            logmsg("WARN", "fg_rt: SubmitFlip GOT hook failed");
            return 0;
        }
        logmsg("OK", "fg_rt: hooked SubmitFlip -> 0x%llx", (unsigned long long)hook_flip);
    } else {
        logmsg("WARN", "fg_rt: SubmitFlip GOT mismatch (0x%llx != 0x%llx)",
               (unsigned long long)cur_flip, (unsigned long long)syms.fn_submit_flip);
    }

    if (syms.fn_set_flip_rate) {
        uint64_t cur_sfr = 0;
        uint64_t hook_sfr = cave_va + FG_ENTRY_SET_FLIP_RATE;
        if (!proc_read(pid, base + VO_SET_FLIP_RATE_GOT_RVA, (uint8_t *)&cur_sfr, 8) &&
            cur_sfr == syms.fn_set_flip_rate &&
            !proc_write(pid, base + VO_SET_FLIP_RATE_GOT_RVA, (const uint8_t *)&hook_sfr, 8) &&
            !proc_read(pid, base + VO_SET_FLIP_RATE_GOT_RVA, (uint8_t *)&rb, 8) && rb == hook_sfr)
            logmsg("OK", "fg_rt: hooked SetFlipRate -> 0x%llx", (unsigned long long)hook_sfr);
    }

    {
        unsigned k, hooked = 0;
        for (k = 0; k < 6; k++) {
            uint64_t hook_a = cave_va + FG_ENTRY_AGC_0 + (uint64_t)(k * 8u);
            if (syms.fn_agc[k] &&
                !proc_write(pid, base + AGC_GOT_RVAS[k], (const uint8_t *)&hook_a, 8) &&
                !proc_read(pid, base + AGC_GOT_RVAS[k], (uint8_t *)&rb, 8) && rb == hook_a)
                hooked++;
        }
        logmsg("OK", "fg_rt: hooked %u/6 libSceAgcDriver GOT slots", hooked);
    }

    return 1;
}

static void hook_fg_rt_upscalers(uint32_t pid, uint64_t base) {
    uint64_t cave_va = base + FG_RT_CAVE_RVA;
    uint64_t hook_taa = cave_va + FG_ENTRY_TAA2U_EXEC;
    uint64_t hook_pssr = cave_va + FG_ENTRY_PSSR_EXEC;
    uint64_t cur_taa = 0, cur_pssr = 0, rb = 0;
    unsigned t;

    for (t = 0; t < FG_RT_REL_TRIES; t++) {
        if (kill((pid_t)pid, 0) != 0)
            return;
        if (!proc_read(pid, base + TAA2U_EXEC_VTABLE_RVA, (uint8_t *)&cur_taa, 8) &&
            !proc_read(pid, base + PSSR_EXEC_VTABLE_RVA, (uint8_t *)&cur_pssr, 8) &&
            cur_taa != 0 && cur_pssr != 0)
            break;
        usleep(FG_RT_REL_USEC);
    }

    if (cur_taa == base + TAA2U_EXEC_RVA &&
        !proc_write(pid, base + TAA2U_EXEC_VTABLE_RVA, (const uint8_t *)&hook_taa, 8) &&
        !proc_read(pid, base + TAA2U_EXEC_VTABLE_RVA, (uint8_t *)&rb, 8) && rb == hook_taa)
        logmsg("OK", "fg_rt: hooked TAA2U::Execute -> 0x%llx", (unsigned long long)hook_taa);

    if (cur_pssr == base + PSSR_EXEC_RVA &&
        !proc_write(pid, base + PSSR_EXEC_VTABLE_RVA, (const uint8_t *)&hook_pssr, 8) &&
        !proc_read(pid, base + PSSR_EXEC_VTABLE_RVA, (uint8_t *)&rb, 8) && rb == hook_pssr)
        logmsg("OK", "fg_rt: hooked PSSR::Execute -> 0x%llx", (unsigned long long)hook_pssr);
}

static void wait_and_dump_fg_runtime(uint32_t pid, uint64_t base) {
    struct fg_rt_ctx ctx;
    unsigned t;
    int exited = 0;

    memset(&ctx, 0, sizeof(ctx));
    for (t = 0; t < FG_RT_WAIT_TRIES * 2u; t++) {
        if (kill((pid_t)pid, 0) != 0) {
            exited = 1;
            break;
        }
        if (!proc_read(pid, base + FG_RT_CTX_RVA, (uint8_t *)&ctx, (uint32_t)sizeof(ctx)) &&
            ctx.exec_count >= 920u)
            break;
        usleep(FG_RT_WAIT_USEC);
    }

    if (exited)
        logmsg("WARN", "fg_rt: game exited during wait (last snapshot below)");

    logmsg("OK", "fg_rt: flips=%u execs=%u mode=%u (%s) dt=%u us avg=%u us buf_mask=0x%x flip_mode=%u",
           ctx.flip_count, ctx.exec_count, ctx.exec_mode,
           ctx.exec_mode == 6u ? "TAA2U" : (ctx.exec_mode == 5u ? "PSSR" : "?"),
           ctx.last_dt_us, ctx.avg_dt_us, ctx.buf_idx_mask, ctx.last_flip_mode);
    logmsg("INFO", "fg_rt: vo_handle=%d swap[0]=0x%llx swap[1]=0x%llx reg_state=0x%x",
           ctx.vo_handle, (unsigned long long)ctx.swap_bufs[0],
           (unsigned long long)ctx.swap_bufs[1], ctx.reg_state);
    logmsg("OK", "fg_rt: buf[2] alloc_rc=0x%x map_rc=0x%x reg_rc=0x%x va=0x%llx phys=0x%llx",
           (unsigned)ctx.fg_alloc_rc, (unsigned)ctx.fg_map_rc, (unsigned)ctx.fg_buf_rc,
           (unsigned long long)ctx.fg_buf_va, (unsigned long long)ctx.fg_buf_phys);
    logmsg("INFO", "fg_rt: gpu_ctx=0x%llx flip_st_rc=0x%x count=%llu proc_t=%llu flipArg=%lld curBuf=%d qNum=%d",
           (unsigned long long)ctx.gpu_ctx_va, (unsigned)ctx.flip_st_rc,
           (unsigned long long)ctx.flip_st_raw[0],
           (unsigned long long)ctx.flip_st_raw[1],
           (long long)ctx.flip_st_raw[3],
           (int)(ctx.flip_st_raw[7] & 0xffffffffu),
           (int)(ctx.flip_st_raw[6] & 0xffffffffu));
    logmsg("INFO", "fg_rt: flip_st[4..7] %016llx %016llx %016llx %016llx",
           (unsigned long long)ctx.flip_st_raw[4], (unsigned long long)ctx.flip_st_raw[5],
           (unsigned long long)ctx.flip_st_raw[6], (unsigned long long)ctx.flip_st_raw[7]);
    logmsg("OK", "fg_rt: rate=%d test_flip cnt=%u rc=0x%x saw_buf2=%u",
           ctx.game_flip_rate, ctx.test_flip_cnt, (unsigned)ctx.test_flip_rc, ctx.saw_buf2);
    logmsg("OK", "fg_rt: agc_calls [0]=%u [1]=%u [2]=%u [3]=%u [4]=%u [5]=%u",
           ctx.agc_calls[0], ctx.agc_calls[1], ctx.agc_calls[2],
           ctx.agc_calls[3], ctx.agc_calls[4], ctx.agc_calls[5]);
    if (ctx.agc0_captured) {
        unsigned a;
        logmsg("OK", "fg_rt: agc[0] args rdi=0x%llx rsi=0x%llx rdx=0x%llx",
               (unsigned long long)ctx.agc0_args[0], (unsigned long long)ctx.agc0_args[1],
               (unsigned long long)ctx.agc0_args[2]);
        logmsg("OK", "fg_rt: agc[0] args rcx=0x%llx r8=0x%llx r9=0x%llx",
               (unsigned long long)ctx.agc0_args[3], (unsigned long long)ctx.agc0_args[4],
               (unsigned long long)ctx.agc0_args[5]);
        for (a = 0; a < 6; a++) {
            uint64_t va = ctx.agc0_args[a];
            if (va >= 0x100000ull && va < 0x0000800000000000ull) {
                uint32_t dw[8];
                memset(dw, 0, sizeof(dw));
                if (!proc_read(pid, va, (uint8_t *)dw, (uint32_t)sizeof(dw)))
                    logmsg("INFO", "fg_rt:   agc[0] arg%u @0x%llx: %08x %08x %08x %08x %08x %08x %08x %08x",
                           a, (unsigned long long)va,
                           dw[0], dw[1], dw[2], dw[3], dw[4], dw[5], dw[6], dw[7]);
            }
        }
    }
    if (ctx.agc1_captured) {
        unsigned a;
        logmsg("OK", "fg_rt: agc[1] args rdi=0x%llx rsi=0x%llx rdx=0x%llx",
               (unsigned long long)ctx.agc1_args[0], (unsigned long long)ctx.agc1_args[1],
               (unsigned long long)ctx.agc1_args[2]);
        logmsg("OK", "fg_rt: agc[1] args rcx=0x%llx r8=0x%llx r9=0x%llx",
               (unsigned long long)ctx.agc1_args[3], (unsigned long long)ctx.agc1_args[4],
               (unsigned long long)ctx.agc1_args[5]);
        for (a = 0; a < 6; a++) {
            uint64_t va = ctx.agc1_args[a];
            if (va >= 0x100000ull && va < 0x0000800000000000ull) {
                uint32_t dw[8];
                memset(dw, 0, sizeof(dw));
                if (!proc_read(pid, va, (uint8_t *)dw, (uint32_t)sizeof(dw)))
                    logmsg("INFO", "fg_rt:   agc[1] arg%u @0x%llx: %08x %08x %08x %08x %08x %08x %08x %08x",
                           a, (unsigned long long)va,
                           dw[0], dw[1], dw[2], dw[3], dw[4], dw[5], dw[6], dw[7]);
            }
        }
        logmsg("OK", "fg_rt: agc[1] live[0..3]: %016llx %016llx %016llx %016llx",
               (unsigned long long)ctx.agc1_struct[0], (unsigned long long)ctx.agc1_struct[1],
               (unsigned long long)ctx.agc1_struct[2], (unsigned long long)ctx.agc1_struct[3]);
        logmsg("OK", "fg_rt: agc[1] live[4..7]: %016llx %016llx %016llx %016llx",
               (unsigned long long)ctx.agc1_struct[4], (unsigned long long)ctx.agc1_struct[5],
               (unsigned long long)ctx.agc1_struct[6], (unsigned long long)ctx.agc1_struct[7]);
    }
    if (ctx.agc0_captured) {
        logmsg("OK", "fg_rt: agc[0] live[0..3]: %016llx %016llx %016llx %016llx",
               (unsigned long long)ctx.agc0_struct[0], (unsigned long long)ctx.agc0_struct[1],
               (unsigned long long)ctx.agc0_struct[2], (unsigned long long)ctx.agc0_struct[3]);
        logmsg("OK", "fg_rt: agc[0] live[4..7]: %016llx %016llx %016llx %016llx",
               (unsigned long long)ctx.agc0_struct[4], (unsigned long long)ctx.agc0_struct[5],
               (unsigned long long)ctx.agc0_struct[6], (unsigned long long)ctx.agc0_struct[7]);
    }
    logmsg("OK", "fg_rt: pace thr_rc=0x%x gpu_rc=0x%x fg_flips=%u skips=%u seq=%u/%u",
           (unsigned)ctx.pace_thr_rc, (unsigned)ctx.gpu_rc1,
           ctx.fg_flip_cnt, ctx.fg_skip_cnt, ctx.gpu_done_seq, ctx.pending_seq);
    {
        unsigned k;
        logmsg("OK", "fg_rt: taa_params[0..3]: %016llx %016llx %016llx %016llx",
               (unsigned long long)ctx.agc0_struct[0], (unsigned long long)ctx.agc0_struct[1],
               (unsigned long long)ctx.agc0_struct[2], (unsigned long long)ctx.agc0_struct[3]);
        logmsg("OK", "fg_rt: taa_params[4..7]: %016llx %016llx %016llx %016llx",
               (unsigned long long)ctx.agc0_struct[4], (unsigned long long)ctx.agc0_struct[5],
               (unsigned long long)ctx.agc0_struct[6], (unsigned long long)ctx.agc0_struct[7]);
        logmsg("OK", "fg_rt: taa_p[8..11]:     %016llx %016llx %016llx %016llx",
               (unsigned long long)ctx.agc1_struct[0], (unsigned long long)ctx.agc1_struct[1],
               (unsigned long long)ctx.agc1_struct[2], (unsigned long long)ctx.agc1_struct[3]);
        logmsg("OK", "fg_rt: taa_p[12..15]:    %016llx %016llx %016llx %016llx",
               (unsigned long long)ctx.agc1_struct[4], (unsigned long long)ctx.agc1_struct[5],
               (unsigned long long)ctx.agc1_struct[6], (unsigned long long)ctx.agc1_struct[7]);
        {
            uint64_t objs[10];
            unsigned oi;
            for (oi = 0; oi < 8u; oi++) objs[oi] = ctx.agc1_struct[oi];
            objs[8] = 0; objs[9] = 0;
            if (ctx.agc0_struct[0] >= 0x100000000ull)
                proc_read(pid, ctx.agc0_struct[0] + 8u, (uint8_t *)&objs[8], 8u);
            if (ctx.agc0_struct[5] >= 0x100000000ull)
                proc_read(pid, ctx.agc0_struct[5] + 8u, (uint8_t *)&objs[9], 8u);
            for (k = 0; k < 10u; k++) {
                uint64_t obj = objs[k];
                uint32_t d[32];
                if (obj < 0x100000000ull || obj >= 0x0000004000000000ull || (obj & 7ull))
                    continue;
                memset(d, 0, sizeof(d));
                if (!proc_read(pid, obj, (uint8_t *)d, (uint32_t)sizeof(d))) {
                    uint64_t tptr = ((uint64_t)d[31] << 32) | d[30];
                    uint32_t td[8];
                    if (tptr < 0x100000000ull || tptr >= 0x0000004000000000ull)
                        tptr = ((uint64_t)d[7] << 32) | d[6];
                    if (tptr >= 0x100000000ull && tptr < 0x0000004000000000ull &&
                        !proc_read(pid, tptr, (uint8_t *)td, (uint32_t)sizeof(td))) {
                        logmsg("OK", "fg_rt: T# x[%u] @0x%llx: %08x %08x %08x %08x %08x %08x %08x %08x",
                               k, (unsigned long long)tptr,
                               td[0], td[1], td[2], td[3], td[4], td[5], td[6], td[7]);
                    } else {
                        logmsg("INFO", "fg_rt: obj x[%u] @0x%llx: vt=%08x w2=%08x w6=%08x w14=%08x",
                               k, (unsigned long long)obj, d[0], d[2], d[6], d[14]);
                    }
                }
            }
        }
        if (ctx.fg_buf_va) {
            float vel[16];
            memset(vel, 0, sizeof(vel));
            if (!proc_read(pid, ctx.fg_buf_va + 0x01fe0400ull, (uint8_t *)vel, (uint32_t)sizeof(vel))) {
                logmsg("OK", "fg_rt: vel_samples[0..3]: (%.4f,%.4f) (%.4f,%.4f) (%.4f,%.4f) (%.4f,%.4f)",
                       (double)vel[0], (double)vel[1], (double)vel[2], (double)vel[3],
                       (double)vel[4], (double)vel[5], (double)vel[6], (double)vel[7]);
                logmsg("OK", "fg_rt: vel_samples[4..7]: (%.4f,%.4f) (%.4f,%.4f) (%.4f,%.4f) (%.4f,%.4f)",
                       (double)vel[8], (double)vel[9], (double)vel[10], (double)vel[11],
                       (double)vel[12], (double)vel[13], (double)vel[14], (double)vel[15]);
            }
        }
        if (ctx.swap_bufs[0] && ctx.agc0_struct[5] >= 0x100000000ull) {
            uint64_t sub = 0, tptr = 0;
            if (!proc_read(pid, ctx.agc0_struct[5] + 8u, (uint8_t *)&sub, 8u) &&
                sub >= 0x100000000ull &&
                !proc_read(pid, sub + 0x78u, (uint8_t *)&tptr, 8u) &&
                tptr >= 0x100000000ull) {
                uint64_t pool_base = tptr & ~0xfffffull;
                uint32_t want0 = (uint32_t)(ctx.swap_bufs[0] >> 8);
                uint32_t want1 = (uint32_t)(ctx.swap_bufs[1] >> 8);
                uint32_t buf[4096];
                unsigned off, found = 0;
                for (off = 0; off < 0x100000u && found < 2u; off += (unsigned)sizeof(buf)) {
                    if (!proc_read(pid, pool_base + off, (uint8_t *)buf, (uint32_t)sizeof(buf))) {
                        unsigned j;
                        for (j = 0; j + 8u <= 4096u; j += 2u) {
                            if ((buf[j] == want0 || buf[j] == want1) && (buf[j + 3] >> 28) == 9u) {
                                logmsg("OK", "fg_rt: T# swap @0x%llx: %08x %08x %08x %08x %08x %08x %08x %08x",
                                       (unsigned long long)(pool_base + off + j * 4u),
                                       buf[j+0], buf[j+1], buf[j+2], buf[j+3],
                                       buf[j+4], buf[j+5], buf[j+6], buf[j+7]);
                                found++;
                                if (found >= 2u) break;
                            }
                        }
                    }
                }
            }
        }
    }
    if (ctx.gpu_ctx_va >= 0x100000ull && ctx.gpu_ctx_va < 0x0000800000000000ull) {
        uint64_t inner = 0, gq[16];
        if (!proc_read(pid, ctx.gpu_ctx_va + 0x10u, (uint8_t *)&inner, 8) &&
            inner >= 0x100000ull && inner < 0x0000800000000000ull) {
            memset(gq, 0, sizeof(gq));
            if (!proc_read(pid, inner, (uint8_t *)gq, (uint32_t)sizeof(gq))) {
                unsigned r;
                logmsg("INFO", "fg_rt: gpu_inner=0x%llx", (unsigned long long)inner);
                for (r = 0; r < 16; r += 4)
                    logmsg("INFO", "fg_rt: inner[+%02x] %016llx %016llx %016llx %016llx",
                           r * 8u,
                           (unsigned long long)gq[r], (unsigned long long)gq[r+1],
                           (unsigned long long)gq[r+2], (unsigned long long)gq[r+3]);
            }
        }
    }
}
#else
static int install_fg_runtime(uint32_t pid, uint64_t base, int *frozen, int *already) {
    (void)pid; (void)base; (void)frozen; (void)already;
    return 0;
}
static void hook_fg_rt_upscalers(uint32_t pid, uint64_t base) {
    (void)pid; (void)base;
}
static void wait_and_dump_fg_runtime(uint32_t pid, uint64_t base) {
    (void)pid; (void)base;
}
#endif
