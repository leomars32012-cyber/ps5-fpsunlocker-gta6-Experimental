/* NativeFG integration: upstream HSgod runtime/installer.
 * The only fork-specific ABI adjustment is the context slot at 0x0db60000,
 * kept clear of the active relocated heap-page array. */
#define VO_REG_BUFS2_GOT_RVA       0xa3eaa28u
#define VO_SUBMIT_FLIP_GOT_RVA     0xa3eaa70u
#define VO_SET_FLIP_RATE_GOT_RVA   0xa3eaab8u
#define AGC_COMPUTE_GOT_RVA        0xa3eb488u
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

static inline int fg_rt_blob_fits(size_t blob_size) {
    return blob_size != 0u && blob_size <= (size_t)FG_RT_CAVE_CAPACITY;
}

/* Host-side contract for the upstream dynamic cave scan: 00/90/CC are padding. */
static inline int __attribute__((unused)) fg_rt_cave_status(const uint8_t *cur, const uint8_t *blob, size_t blob_len) {
    size_t i;
    int installed;
    if (!cur || !blob || !fg_rt_blob_fits(blob_len))
        return -1;
    installed = memcmp(cur, blob, blob_len) == 0;
    for (i = installed ? blob_len : 0u; i < (size_t)FG_RT_CAVE_CAPACITY; i++) {
        if (cur[i] != 0x00u && cur[i] != 0x90u && cur[i] != 0xccu)
            return -1;
    }
    return installed ? 1 : 0;
}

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

static uint32_t g_fg_cave_rva = 0u;

static int patch_fg_blob_cave_rva(uint8_t *blob, size_t len, uint32_t cave_rva) {
    uint8_t pat[4], rep[4];
    size_t i;
    int patched = 0;

    put32le(pat, FG_RT_CAVE_MAGIC);
    put32le(rep, cave_rva);
    for (i = 0; i + 4u <= len; i++) {
        if (!memcmp(blob + i, pat, 4u)) {
            memcpy(blob + i, rep, 4u);
            patched++;
            i += 3u;
        }
    }
    return patched;
}

static int find_clean_fg_cave(uint32_t pid, uint64_t base, size_t blob_sz, uint32_t *out_rva) {
    uint8_t tail[FG_RT_CAVE_END_RVA - FG_RT_CAVE_MIN_RVA];
    size_t tail_sz = sizeof(tail);
    size_t off;

    if (!fg_rt_blob_fits(blob_sz) || blob_sz > tail_sz)
        return 0;
    if (proc_read(pid, base + FG_RT_CAVE_MIN_RVA, tail, (uint32_t)tail_sz))
        return 0;

    /* Scan from top of the 16 KB .text tail downwards in 64-byte steps so we stay clear
     * of low-end caves (0x8f69300..0x8f69800) used by force120hz and XML patchers. */
    off = (tail_sz - blob_sz) & ~(size_t)0x3fu;
    for (;;) {
        size_t j;
        int clean = 1;
        for (j = 0; j < blob_sz; j++) {
            uint8_t b = tail[off + j];
            if (b != 0x00 && b != 0x90 && b != 0xcc) {
                clean = 0;
                break;
            }
        }
        if (clean) {
            *out_rva = FG_RT_CAVE_MIN_RVA + (uint32_t)off;
            return 1;
        }
        if (off < 0x40u)
            break;
        off -= 0x40u;
    }
    return 0;
}

static int install_fg_runtime(uint32_t pid, uint64_t base, int *frozen, int *already) {
    struct fg_rt_syms syms;
    struct fg_rt_ctx zero_ctx;
    uint8_t cur_syms[sizeof(syms)];
    uint8_t blob[sizeof(FG_RUNTIME_BLOB)];
    uint8_t cur_blob[sizeof(FG_RUNTIME_BLOB)];
    uint32_t vo_h = 0, kern_h = 0;
    uint32_t cave_rva = 0u;
    uint64_t cave_va = 0, hook_reg = 0, hook_flip = 0;
    uint64_t cur_reg = 0, cur_flip = 0, rb = 0;
    unsigned tries;
    int unfreezed = 0, sym_st;
    uint32_t out_w = (g_output_res == 1440u) ? 2560u : ((g_output_res == 1080u) ? 1920u : 3840u);
    uint32_t out_h = (g_output_res == 1440u) ? 1440u : ((g_output_res == 1080u) ? 1080u : 2160u);

    g_fg_cave_rva = 0u;
    if (FG_RT_CTX_RVA < NEW_ARRAY_RVA ||
        (uint64_t)FG_RT_CTX_RVA + sizeof(zero_ctx) > NEW_ARRAY_END_RVA ||
        (uint64_t)NEW_ARRAY_RVA + (uint64_t)g_heap_pages * 8u > FG_RT_CTX_RVA) {
        logmsg("WARN", "fg_rt: relocated upstream context overlaps the active heap-page array");
        return 0;
    }
    memset(&syms, 0, sizeof(syms));
    syms.magic = FG_CTX_MAGIC;
    syms.flags = 15u; /* bit0: buf2, bit1: dma, bit2: pace, bit3: RDNA2 CS blend */
    syms.base = base;
    syms.fn_taa2u_exec = base + TAA2U_EXEC_RVA;
    syms.fn_pssr_exec = base + PSSR_EXEC_RVA;
    syms.out_w = out_w;
    syms.out_h = out_h;
    syms.inv_out_w_bits = float_bits(1.0f / (float)out_w);
    syms.inv_out_h_bits = float_bits(1.0f / (float)out_h);
    syms.half_out_w_bits = float_bits(0.5f * (float)out_w);
    syms.half_out_h_bits = float_bits(0.5f * (float)out_h);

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

    proc_read(pid, base + VO_SUBMIT_FLIP_GOT_RVA, (uint8_t *)&cur_flip, 8);
    if (cur_reg >= base + FG_RT_CAVE_MIN_RVA && cur_reg < base + FG_RT_CAVE_END_RVA &&
        cur_flip == cur_reg + FG_ENTRY_SUBMIT_FLIP) {
        g_fg_cave_rva = (uint32_t)(cur_reg - base);
        logmsg("OK", "fg_rt: already hooked at 0x%llx (cave 0x%x)",
               (unsigned long long)cur_reg, g_fg_cave_rva);
        *already = 1;
        return 1;
    }

    if (kernel_dynlib_handle((pid_t)pid, "libkernel.sprx", &kern_h) == 0 && kern_h != 0) {
        syms.fn_alloc_dmem = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelAllocateDirectMemory");
        syms.fn_map_dmem = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelMapDirectMemory");
        syms.fn_dmem_size = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelGetDirectMemorySize");
        syms.fn_proc_time_us = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelGetProcessTime");
        syms.fn_pth_create = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "scePthreadCreate");
        syms.fn_usleep = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelUsleep");
        memcpy(syms.thr_name, "fg_pace", 8);
    }
    proc_read(pid, base + AGC_COMPUTE_GOT_RVA, (uint8_t *)&syms.fn_agc_compute, 8);
    {
#include "fg_shader_blob.h"
        if (sizeof(FG_SHADER_BLOB) <= sizeof(syms.shader_code)) {
            syms.shader_size = (uint32_t)sizeof(FG_SHADER_BLOB);
            memcpy(syms.shader_code, FG_SHADER_BLOB, sizeof(FG_SHADER_BLOB));
            logmsg("OK", "fg_rt: loaded PS5 Oberon gfx1013 MCFG shader (%u B, %ux%u)",
                   (unsigned)syms.shader_size, out_w, out_h);
        }
    }
    logmsg("INFO", "fg_rt: syms alloc=0x%llx map=0x%llx dsz=0x%llx time=0x%llx agc=0x%llx blob=%u B",
           (unsigned long long)syms.fn_alloc_dmem, (unsigned long long)syms.fn_map_dmem,
           (unsigned long long)syms.fn_dmem_size, (unsigned long long)syms.fn_proc_time_us,
           (unsigned long long)syms.fn_agc_compute, (unsigned)sizeof(FG_RUNTIME_BLOB));

    if (proc_read(pid, base + FG_RT_SYMS_RVA, cur_syms, (uint32_t)sizeof(cur_syms))) {
        logmsg("WARN", "fg_rt: could not read RELRO padding at 0x%x", FG_RT_SYMS_RVA);
        return 0;
    }
    sym_st = region_clean_or_matches(cur_syms, (const uint8_t *)&syms, sizeof(syms));
    if (sym_st < 0) {
        logmsg("WARN", "fg_rt: RELRO padding at 0x%x is not clean", FG_RT_SYMS_RVA);
        return 0;
    }

    if (!find_clean_fg_cave(pid, base, sizeof(blob), &cave_rva)) {
        logmsg("WARN", "fg_rt: no clean .text cave found in 0x%x..0x%x for %u B blob",
               FG_RT_CAVE_MIN_RVA, FG_RT_CAVE_END_RVA, (unsigned)sizeof(blob));
        return 0;
    }

    memcpy(blob, FG_RUNTIME_BLOB, sizeof(blob));
    if (patch_fg_blob_cave_rva(blob, sizeof(blob), cave_rva) <= 0) {
        logmsg("WARN", "fg_rt: failed to relocate blob for cave 0x%x", cave_rva);
        return 0;
    }

    cave_va = base + cave_rva;
    hook_reg = cave_va + FG_ENTRY_REG_BUFS2;
    hook_flip = cave_va + FG_ENTRY_SUBMIT_FLIP;
    logmsg("OK", "fg_rt: selected clean .text cave 0x%x (%u B)", cave_rva, (unsigned)sizeof(blob));

    if (sym_st == 0) {
        if (proc_write(pid, base + FG_RT_SYMS_RVA, (const uint8_t *)&syms, (uint32_t)sizeof(syms)) ||
            proc_read(pid, base + FG_RT_SYMS_RVA, cur_syms, (uint32_t)sizeof(cur_syms)) ||
            memcmp(cur_syms, &syms, sizeof(syms))) {
            logmsg("WARN", "fg_rt: RELRO syms write failed");
            return 0;
        }
    }
    memset(&zero_ctx, 0, sizeof(zero_ctx));
    proc_write(pid, base + FG_RT_CTX_RVA, (const uint8_t *)&zero_ctx, (uint32_t)sizeof(zero_ctx));

    if (proc_write(pid, cave_va, blob, (uint32_t)sizeof(blob)) ||
        proc_read(pid, cave_va, cur_blob, (uint32_t)sizeof(cur_blob)) ||
        memcmp(cur_blob, blob, sizeof(blob))) {
        logmsg("WARN", "fg_rt: blob write failed at 0x%x", cave_rva);
        return 0;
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

    g_fg_cave_rva = cave_rva;
    return 1;
}

static int hook_fg_rt_upscalers(uint32_t pid, uint64_t base) {
    uint64_t cave_va = base + g_fg_cave_rva;
    uint64_t hook_taa = cave_va + FG_ENTRY_TAA2U_EXEC;
    uint64_t hook_pssr = cave_va + FG_ENTRY_PSSR_EXEC;
    uint64_t cur_taa = 0, cur_pssr = 0, rb = 0;
    unsigned t;
    int taa_ok = 0, pssr_ok = 0;

    if (!g_fg_cave_rva)
        return 0;

    for (t = 0; t < FG_RT_REL_TRIES; t++) {
        if (kill((pid_t)pid, 0) != 0)
            return 0;
        if (!proc_read(pid, base + TAA2U_EXEC_VTABLE_RVA, (uint8_t *)&cur_taa, 8) &&
            !proc_read(pid, base + PSSR_EXEC_VTABLE_RVA, (uint8_t *)&cur_pssr, 8) &&
            cur_taa != 0 && cur_pssr != 0)
            break;
        usleep(FG_RT_REL_USEC);
    }

    if (cur_taa == hook_taa) {
        taa_ok = 1;
    } else if (cur_taa == base + TAA2U_EXEC_RVA &&
        !proc_write(pid, base + TAA2U_EXEC_VTABLE_RVA, (const uint8_t *)&hook_taa, 8) &&
        !proc_read(pid, base + TAA2U_EXEC_VTABLE_RVA, (uint8_t *)&rb, 8) && rb == hook_taa) {
        logmsg("OK", "fg_rt: hooked TAA2U::Execute -> 0x%llx", (unsigned long long)hook_taa);
        taa_ok = 1;
    }

    if (cur_pssr == hook_pssr) {
        pssr_ok = 1;
    } else if (cur_pssr == base + PSSR_EXEC_RVA &&
        !proc_write(pid, base + PSSR_EXEC_VTABLE_RVA, (const uint8_t *)&hook_pssr, 8) &&
        !proc_read(pid, base + PSSR_EXEC_VTABLE_RVA, (uint8_t *)&rb, 8) && rb == hook_pssr) {
        logmsg("OK", "fg_rt: hooked PSSR::Execute -> 0x%llx", (unsigned long long)hook_pssr);
        pssr_ok = 1;
    }

    if (!taa_ok)
        logmsg("WARN", "fg_rt: TAA2U::Execute hook did not verify (current=0x%llx)", (unsigned long long)cur_taa);
    if (!pssr_ok)
        logmsg("WARN", "fg_rt: PSSR::Execute hook did not verify (current=0x%llx)", (unsigned long long)cur_pssr);
    return taa_ok && pssr_ok;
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

    logmsg("OK", "fg_rt: cave=0x%x flips=%u execs=%u mode=%u (%s) dt=%u us avg=%u us buf_mask=0x%x",
           g_fg_cave_rva, ctx.flip_count, ctx.exec_count, ctx.exec_mode,
           ctx.exec_mode == 6u ? "TAA2U" : (ctx.exec_mode == 5u ? "PSSR" : "?"),
           ctx.last_dt_us, ctx.avg_dt_us, ctx.buf_idx_mask);
    logmsg("INFO", "fg_rt: vo_handle=%d swap[0]=0x%llx swap[1]=0x%llx reg_state=0x%x",
           ctx.vo_handle, (unsigned long long)ctx.swap_bufs[0],
           (unsigned long long)ctx.swap_bufs[1], ctx.reg_state);
    logmsg("OK", "fg_rt: buf[2] alloc_rc=0x%x map_rc=0x%x reg_rc=0x%x va=0x%llx phys=0x%llx",
           (unsigned)ctx.fg_alloc_rc, (unsigned)ctx.fg_map_rc, (unsigned)ctx.fg_buf_rc,
           (unsigned long long)ctx.fg_buf_va, (unsigned long long)ctx.fg_buf_phys);
    logmsg("INFO", "fg_rt: flip_st_rc=0x%x count=%llu proc_t=%llu flipArg=%lld curBuf=%d qNum=%d",
           (unsigned)ctx.flip_st_rc,
           (unsigned long long)ctx.flip_st_raw[0],
           (unsigned long long)ctx.flip_st_raw[1],
           (long long)ctx.flip_st_raw[3],
           (int)(ctx.flip_st_raw[7] & 0xffffffffu),
           (int)(ctx.flip_st_raw[6] & 0xffffffffu));
    logmsg("OK", "fg_rt: rate=%d flip_rc=0x%x saw_buf2=%u pace thr_rc=0x%x gpu_rc=0x%x fg_flips=%u skips=%u seq=%u/%u",
           ctx.game_flip_rate, (unsigned)ctx.test_flip_rc, ctx.saw_buf2,
           (unsigned)ctx.pace_thr_rc, (unsigned)ctx.gpu_rc1,
           ctx.fg_flip_cnt, ctx.fg_skip_cnt, ctx.gpu_done_seq, ctx.pending_seq);
    logmsg("INFO", "fg_rt: skip_reason ring=%u no_base=%u gpu_fence=%u no_vo=%u velocity=%u min_gap=%u flip_status=%u late=%u queue=%u submit_rc=%u agc_submit=%u",
           ctx.skip_ring_fence, ctx.skip_no_base_ts, ctx.skip_gpu_fence,
           ctx.skip_no_videoout, ctx.skip_velocity, ctx.skip_min_gap,
           ctx.skip_flip_status, ctx.skip_late, ctx.skip_queue, ctx.skip_submit_rc,
           ctx.skip_agc_submit);
    logmsg("INFO", "fg_rt: pacer_poll ok=%u err=%u buf2=%u buf01=%u other=%u",
           ctx.pacer_poll_ok, ctx.pacer_poll_err, ctx.pacer_buf2,
           ctx.pacer_buf01, ctx.pacer_buf_other);
    logmsg("INFO", "fg_rt: fg_present confirmed=%u superseded=%u waiting=%u",
           ctx.fg_present_confirmed, ctx.fg_present_superseded, ctx.fg_present_waiting);
    logmsg("INFO", "fg_rt: pacer_last seq=%u fence=%u pending=%u curBuf=%d late=%u flip_st_rc=%d",
           ctx.last_pacer_seq, ctx.last_pacer_fence, ctx.last_pacer_pending,
           ctx.last_pacer_cur_buf, ctx.last_pacer_late, ctx.last_pacer_flip_st_rc);
    if (ctx.fg_buf_va) {
        uint32_t vel_td[8];
        memset(vel_td, 0, sizeof(vel_td));
        if (!proc_read(pid, ctx.fg_buf_va + 0x01fe0180ull, (uint8_t *)vel_td, (uint32_t)sizeof(vel_td))) {
            uint32_t vw = vel_td[0] ? ((((vel_td[2] & 0xfffu) << 2) | ((vel_td[1] >> 30) & 3u)) + 1u) : 0u;
            uint32_t vh = vel_td[0] ? (((vel_td[2] >> 14) & 0x3fffu) + 1u) : 0u;
            logmsg("OK", "fg_rt: T# vel @+0x01fe0180 (%ux%u) swap=%ux%u: %08x %08x %08x %08x %08x %08x %08x %08x",
                   vw, vh, (unsigned)(ctx.swap_w ? ctx.swap_w : 3840u), (unsigned)(ctx.swap_h ? ctx.swap_h : 2160u),
                   vel_td[0], vel_td[1], vel_td[2], vel_td[3],
                   vel_td[4], vel_td[5], vel_td[6], vel_td[7]);
        }
    }
}
#else
static int install_fg_runtime(uint32_t pid, uint64_t base, int *frozen, int *already) {
    (void)pid; (void)base; (void)frozen; (void)already;
    return 0;
}
static int hook_fg_rt_upscalers(uint32_t pid, uint64_t base) {
    (void)pid; (void)base;
    return 0;
}
static void wait_and_dump_fg_runtime(uint32_t pid, uint64_t base) {
    (void)pid; (void)base;
}
#endif
