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
static inline int fg_rt_blob_fits(size_t blob_size) {
    return blob_size != 0u && blob_size <= (size_t)FG_RT_CAVE_CAPACITY;
}

/* Mixed 00/CC padding is valid. An installed blob is valid only when the rest
 * of the entire reserved cave remains padding. */
static inline int fg_rt_cave_status(const uint8_t *cur, const uint8_t *blob, size_t blob_len) {
    size_t i;
    int installed;
    if (!cur || !blob || !fg_rt_blob_fits(blob_len))
        return -1;
    installed = memcmp(cur, blob, blob_len) == 0;
    for (i = installed ? blob_len : 0u; i < (size_t)FG_RT_CAVE_CAPACITY; i++) {
        if (cur[i] != 0x00u && cur[i] != 0xccu)
            return -1;
    }
    return installed ? 1 : 0;
}

/* Hook writes are transactional: preflight every slot before the first write.
 * If commit fails, restore every slot already pointing at our hook (including
 * a partial installation left by an earlier attempt) in reverse order. */
typedef int (*fg_hook_read_cb)(void *opaque, uint32_t rva, uint64_t *value);
typedef int (*fg_hook_write_cb)(void *opaque, uint32_t rva, uint64_t value);

struct fg_hook_plan {
    uint32_t rva;
    uint64_t expected;
    uint64_t hook;
    const char *name;
    int was_hooked;
    int needs_restore;
};

static size_t fg_hook_rollback(struct fg_hook_plan *plan, size_t count,
                               fg_hook_read_cb read_cb, fg_hook_write_cb write_cb,
                               void *opaque) {
    size_t i, failures = 0;
    for (i = count; i > 0u; i--) {
        struct fg_hook_plan *p = &plan[i - 1u];
        uint64_t check = 0;
        if (!p->needs_restore)
            continue;
        (void)write_cb(opaque, p->rva, p->expected);
        if (read_cb(opaque, p->rva, &check) || check != p->expected)
            failures++;
        else
            p->needs_restore = 0;
    }
    return failures;
}

/* Returns 1 on complete commit, 0 on failure with verified rollback,
 * and -1 if at least one rollback could not be verified. */
static int __attribute__((unused)) fg_hook_transaction(struct fg_hook_plan *plan, size_t count,
                               fg_hook_read_cb read_cb, fg_hook_write_cb write_cb,
                               void *opaque, size_t *failed_index,
                               size_t *rollback_failures) {
    size_t i, rb = 0;
    uint64_t current = 0, readback = 0;
    int preflight_failed = 0, preflight_uncertain = 0;
    if (!plan || !count || !read_cb || !write_cb)
        return 0;
    if (failed_index) *failed_index = count;
    if (rollback_failures) *rollback_failures = 0u;

    /* Full preflight: inspect every slot before changing any pointer. Continue
     * after mismatches so hooks later in the plan can also be recovered. */
    for (i = 0; i < count; i++) {
        plan[i].was_hooked = 0;
        plan[i].needs_restore = 0;
        if (read_cb(opaque, plan[i].rva, &current) != 0) {
            if (!preflight_failed && failed_index) *failed_index = i;
            preflight_failed = 1;
            preflight_uncertain = 1;
            continue;
        }
        if (current == plan[i].hook) {
            plan[i].was_hooked = 1;
            plan[i].needs_restore = 1;
        } else if (current != plan[i].expected) {
            if (!preflight_failed && failed_index) *failed_index = i;
            preflight_failed = 1;
        }
    }
    if (preflight_failed) {
        rb = fg_hook_rollback(plan, count, read_cb, write_cb, opaque);
        if (rollback_failures) *rollback_failures = rb;
        /* An unreadable slot leaves its state unknown: fail closed even if
         * every other recognized hook was successfully restored. */
        return (rb || preflight_uncertain) ? -1 : 0;
    }

    /* Commit only after all 11 (or caller-supplied) slots pass preflight. */
    for (i = 0; i < count; i++) {
        if (plan[i].was_hooked)
            continue;
        /* Mark before write: a failed write may still have partially landed. */
        plan[i].needs_restore = 1;
        if (write_cb(opaque, plan[i].rva, plan[i].hook) != 0 ||
            read_cb(opaque, plan[i].rva, &readback) != 0 ||
            readback != plan[i].hook) {
            if (failed_index) *failed_index = i;
            goto rollback;
        }
    }
    return 1;

rollback:
    rb = fg_hook_rollback(plan, count, read_cb, write_cb, opaque);
    if (rollback_failures) *rollback_failures = rb;
    return rb ? -1 : 0;
}

#ifndef HOST_TEST
struct fg_hook_proc_io {
    uint32_t pid;
    uint64_t base;
};

static int fg_hook_proc_read(void *opaque, uint32_t rva, uint64_t *value) {
    struct fg_hook_proc_io *io = (struct fg_hook_proc_io *)opaque;
    return proc_read(io->pid, io->base + rva, (uint8_t *)value, 8u);
}

static int fg_hook_proc_write(void *opaque, uint32_t rva, uint64_t value) {
    struct fg_hook_proc_io *io = (struct fg_hook_proc_io *)opaque;
    return proc_write(io->pid, io->base + rva, (const uint8_t *)&value, 8u);
}
#endif

#ifndef HOST_TEST
static int fg_rt_abort_stopped(uint32_t pid, int *frozen) {
    if (!frozen || !*frozen) {
        if (kill((pid_t)pid, SIGSTOP) == 0) {
            if (frozen) *frozen = 1;
        } else {
            logmsg("ERROR", "fg_rt: could not stop GTAVI while recovering a prior NativeFG hook state");
        }
    }
    return -1;
}
#endif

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
    struct fg_rt_syms syms, prior_syms;
    struct fg_rt_ctx zero_ctx;
    uint8_t cur_syms[sizeof(syms)];
    uint8_t blob[sizeof(FG_RUNTIME_BLOB)];
    uint8_t cur_cave[FG_RT_CAVE_CAPACITY];
    uint32_t vo_h = 0, kern_h = 0;
    uint64_t cave_va = base + FG_RT_CAVE_RVA;
    unsigned tries, k;
    int unfreezed = 0, sym_st, cave_st, ctx_st, all_already = 1;
    int prior_syms_valid = 0, tx_st;
    size_t hook_fail = 0, rollback_failures = 0;
    uint64_t cur_taa = 0, cur_pssr = 0;
    struct fg_hook_plan hook_plan[11] = {{0}};
    struct fg_hook_proc_io hook_io = { pid, base };
    uint8_t cur_ctx[sizeof(zero_ctx)];

    _Static_assert(sizeof(FG_RUNTIME_BLOB) <= FG_RT_CAVE_CAPACITY,
                   "fg_rt runtime blob exceeds verified executable-text cave");
    if (already)
        *already = 0;
    /* Identify our saved table before any early return. If a previous build
     * left hooks installed, do not resume the process on a later failure. */
    memset(&prior_syms, 0, sizeof(prior_syms));
    if (!proc_read(pid, base + FG_RT_SYMS_RVA, (uint8_t *)&prior_syms,
                   (uint32_t)sizeof(prior_syms)) &&
        prior_syms.magic == FG_CTX_MAGIC && prior_syms.base == base)
        prior_syms_valid = 1;
    if (!*frozen) {
        if (kill((pid_t)pid, SIGSTOP) != 0) {
            logmsg("WARN", "fg_rt: GTAVI could not be frozen at NativeFG entry");
            return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
        }
        *frozen = 1;
    }

    if (!fg_rt_blob_fits(sizeof(FG_RUNTIME_BLOB))) {
        logmsg("WARN", "fg_rt: runtime blob %u B exceeds cave capacity %u B",
               (unsigned)sizeof(FG_RUNTIME_BLOB), (unsigned)FG_RT_CAVE_CAPACITY);
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
    }
    logmsg("INFO", "fg_rt: selected .text cave RVA=[0x%08x,0x%08x) VA=[0x%llx,0x%llx), capacity=%u B blob=%u B",
           FG_RT_CAVE_RVA, FG_RT_CAVE_END_RVA,
           (unsigned long long)cave_va,
           (unsigned long long)(cave_va + FG_RT_CAVE_CAPACITY),
           (unsigned)FG_RT_CAVE_CAPACITY, (unsigned)sizeof(FG_RUNTIME_BLOB));
    if (FG_RT_CTX_RVA < NEW_ARRAY_RVA ||
        (uint64_t)FG_RT_CTX_RVA + sizeof(zero_ctx) > NEW_ARRAY_END_RVA) {
        logmsg("WARN", "fg_rt: relocated context is outside the fork's reserved heap region");
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
    }
    if (g_heap_pages > HEAP_PAGES_ARRAY &&
        (uint64_t)NEW_ARRAY_RVA + (uint64_t)g_heap_pages * 8u > FG_RT_CTX_RVA) {
        logmsg("WARN", "fg_rt: heap page array would overlap the relocated frame-generation context");
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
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
            if (syms.fn_reg_bufs2 && syms.fn_submit_flip)
                break;
        }
        if (*frozen) {
            kill((pid_t)pid, SIGCONT);
            *frozen = 0;
            unfreezed = 1;
        }
        if (kill((pid_t)pid, 0) != 0)
            return prior_syms_valid ? -1 : 0;
        usleep(FG_RT_SYM_USEC);
    }

    if (!syms.fn_reg_bufs2 || !syms.fn_submit_flip) {
        logmsg("WARN", "fg_rt: libSceVideoOut symbols not ready");
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
    }
    if (unfreezed) {
        if (kill((pid_t)pid, SIGSTOP) != 0) {
            logmsg("WARN", "fg_rt: could not refreeze GTAVI after VideoOut symbol wait");
            return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
        }
        *frozen = 1;
        unfreezed = 0;
    }

    /* Establish the fail-safe state before any recovery path can return fatal. */
    if (!*frozen) {
        if (kill((pid_t)pid, SIGSTOP) != 0) {
            logmsg("WARN", "fg_rt: GTAVI could not be frozen before NativeFG preflight");
            return 0;
        }
        *frozen = 1;
    }

    if (kernel_dynlib_handle((pid_t)pid, "libkernel.sprx", &kern_h) == 0 && kern_h != 0) {
        syms.fn_alloc_dmem = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelAllocateDirectMemory");
        syms.fn_map_dmem = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelMapDirectMemory");
        syms.fn_dmem_size = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelGetDirectMemorySize");
        syms.fn_proc_time_us = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, kern_h, "sceKernelGetProcessTime");
    }
    /* prior_syms was captured before symbol resolution for fail-closed recovery. */
    for (k = 0; k < 6; k++) {
        uint64_t got = 0;
        uint64_t our_hook = cave_va + FG_ENTRY_AGC_0 + (uint64_t)(k * 8u);
        if (proc_read(pid, base + AGC_GOT_RVAS[k], (uint8_t *)&got, 8u)) {
            syms.fn_agc[k] = 0;
            logmsg("WARN", "fg_rt: could not read AGC GOT[%u] at RVA=0x%08x",
                   k, AGC_GOT_RVAS[k]);
        } else if (prior_syms_valid && prior_syms.fn_agc[k]) {
            /* Preserve the saved original even if this GOT slot is already hooked. */
            syms.fn_agc[k] = prior_syms.fn_agc[k];
        } else if (prior_syms_valid && got == our_hook) {
            /* No saved original exists, so restoring this pointer cannot be safe. */
            logmsg("ERROR", "fg_rt: AGC GOT[%u] is hooked but the saved original target is missing; leaving GTAVI stopped", k);
            return -1;
        } else {
            /* A prior table recorded no target for this slot; use the current
             * non-hook pointer and refresh our owned table before installation. */
            syms.fn_agc[k] = got;
        }
    }
    for (k = 0; k < 6; k++) {
        if (!syms.fn_agc[k]) {
            logmsg(prior_syms_valid ? "ERROR" : "WARN",
                   "fg_rt: AGC GOT[%u] target is unavailable%s",
                   k, prior_syms_valid ? "; cannot safely recover prior hooks" : "");
            return prior_syms_valid ? -1 : 0;
        }
    }

    /* Both upscaler vtables must be ready before the transaction begins.
     * Briefly resume only while waiting, then freeze again for the full commit. */
    for (tries = 0; tries < FG_RT_REL_TRIES; tries++) {
        if (kill((pid_t)pid, 0) != 0)
            return 0;
        if (!proc_read(pid, base + TAA2U_EXEC_VTABLE_RVA, (uint8_t *)&cur_taa, 8u) &&
            !proc_read(pid, base + PSSR_EXEC_VTABLE_RVA, (uint8_t *)&cur_pssr, 8u) &&
            cur_taa != 0u && cur_pssr != 0u)
            break;
        if (*frozen) {
            if (kill((pid_t)pid, SIGCONT) != 0) {
                logmsg("WARN", "fg_rt: could not resume GTAVI while waiting for upscaler vtables");
                return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
            }
            *frozen = 0;
            unfreezed = 1;
        }
        usleep(FG_RT_REL_USEC);
    }
    if (!cur_taa || !cur_pssr) {
        logmsg("WARN", "fg_rt: upscaler vtables did not become readable; no hook pointers changed");
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
    }
    if (unfreezed) {
        if (kill((pid_t)pid, SIGSTOP) != 0) {
            logmsg("WARN", "fg_rt: could not refreeze GTAVI before transactional hook commit");
            return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
        }
        *frozen = 1;
        unfreezed = 0;
    }

    /* Never commit live pointer redirects unless the game is definitely stopped. */
    if (!*frozen) {
        if (kill((pid_t)pid, SIGSTOP) != 0) {
            logmsg("WARN", "fg_rt: GTAVI could not be frozen; transactional hook commit skipped");
            return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
        }
        *frozen = 1;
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
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
    }
    sym_st = prior_syms_valid
        ? (memcmp(cur_syms, &syms, sizeof(syms)) == 0 ? 1 : 0)
        : region_clean_or_matches(cur_syms, (const uint8_t *)&syms, sizeof(syms));
    if (sym_st < 0) {
        logmsg("WARN", "fg_rt: RELRO padding at 0x%x is not clean", FG_RT_SYMS_RVA);
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
    }

    if (proc_read(pid, base + FG_RT_CTX_RVA, cur_ctx, (uint32_t)sizeof(cur_ctx))) {
        logmsg("WARN", "fg_rt: could not read fork-relocated context at 0x%x", FG_RT_CTX_RVA);
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
    }
    ctx_st = region_clean_or_matches(cur_ctx, (const uint8_t *)&zero_ctx, sizeof(zero_ctx));
    if (ctx_st < 0) {
        logmsg("WARN", "fg_rt: fork-relocated context at 0x%x is not clean", FG_RT_CTX_RVA);
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
    }

    memcpy(blob, FG_RUNTIME_BLOB, sizeof(blob));

    if (proc_read(pid, cave_va, cur_cave, (uint32_t)sizeof(cur_cave))) {
        logmsg("WARN", "fg_rt: could not read complete .text cave RVA=[0x%08x,0x%08x)",
               FG_RT_CAVE_RVA, FG_RT_CAVE_END_RVA);
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
    }
    cave_st = fg_rt_cave_status(cur_cave, blob, sizeof(blob));
    if (cave_st < 0) {
        logmsg("WARN", "fg_rt: cave preflight failed; non-padding bytes found in RVA=[0x%08x,0x%08x)",
               FG_RT_CAVE_RVA, FG_RT_CAVE_END_RVA);
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
    }
    logmsg("INFO", "fg_rt: cave preflight RVA=[0x%08x,0x%08x) bytes=%u state=%s",
           FG_RT_CAVE_RVA, FG_RT_CAVE_END_RVA, (unsigned)FG_RT_CAVE_CAPACITY,
           cave_st == 1 ? "exact blob already present" : "00/CC padding verified");

    all_already = (sym_st == 1 && ctx_st == 1 && cave_st == 1);

    if (sym_st == 0) {
        if (proc_write(pid, base + FG_RT_SYMS_RVA, (const uint8_t *)&syms, (uint32_t)sizeof(syms)) ||
            proc_read(pid, base + FG_RT_SYMS_RVA, cur_syms, (uint32_t)sizeof(cur_syms)) ||
            memcmp(cur_syms, &syms, sizeof(syms))) {
            logmsg("WARN", "fg_rt: RELRO syms write/readback failed at RVA=0x%08x", FG_RT_SYMS_RVA);
            return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
        }
        all_already = 0;
    }
    if (ctx_st == 0 &&
        (proc_write(pid, base + FG_RT_CTX_RVA, (const uint8_t *)&zero_ctx, (uint32_t)sizeof(zero_ctx)) ||
         proc_read(pid, base + FG_RT_CTX_RVA, cur_ctx, (uint32_t)sizeof(cur_ctx)) ||
         memcmp(cur_ctx, &zero_ctx, sizeof(zero_ctx)))) {
        logmsg("WARN", "fg_rt: fork-relocated context initialization/readback failed at RVA=0x%08x", FG_RT_CTX_RVA);
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
    } else if (ctx_st == 0) {
        all_already = 0;
    }

    if (cave_st == 0) {
        if (proc_write(pid, cave_va, blob, (uint32_t)sizeof(blob)) ||
            proc_read(pid, cave_va, cur_cave, (uint32_t)sizeof(cur_cave)) ||
            fg_rt_cave_status(cur_cave, blob, sizeof(blob)) != 1) {
            logmsg("WARN", "fg_rt: cave write/readback failed RVA=[0x%08x,0x%08x)",
                   FG_RT_CAVE_RVA, FG_RT_CAVE_END_RVA);
            return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
        }
        all_already = 0;
    }
    logmsg("OK", "fg_rt: cave RVA=[0x%08x,0x%08x) VA=[0x%llx,0x%llx) blob=%u/%u B readback=OK",
           FG_RT_CAVE_RVA, FG_RT_CAVE_END_RVA,
           (unsigned long long)cave_va,
           (unsigned long long)(cave_va + FG_RT_CAVE_CAPACITY),
           (unsigned)sizeof(blob), (unsigned)FG_RT_CAVE_CAPACITY);

    if (!syms.fn_set_flip_rate) {
        logmsg("WARN", "fg_rt: sceVideoOutSetFlipRate symbol unavailable; preflight rejected before any hook write");
        return prior_syms_valid ? fg_rt_abort_stopped(pid, frozen) : 0;
    }
    for (k = 0; k < 6; k++) {
        if (!syms.fn_agc[k]) {
            logmsg("WARN", "fg_rt: AGC GOT[%u] target unavailable; preflight rejected before any hook write", k);
            return 0;
        }
    }

    hook_plan[0] = (struct fg_hook_plan){ VO_REG_BUFS2_GOT_RVA, syms.fn_reg_bufs2,
        cave_va + FG_ENTRY_REG_BUFS2, "VideoOut RegisterBuffers2", 0, 0 };
    hook_plan[1] = (struct fg_hook_plan){ VO_SUBMIT_FLIP_GOT_RVA, syms.fn_submit_flip,
        cave_va + FG_ENTRY_SUBMIT_FLIP, "VideoOut SubmitFlip", 0, 0 };
    hook_plan[2] = (struct fg_hook_plan){ VO_SET_FLIP_RATE_GOT_RVA, syms.fn_set_flip_rate,
        cave_va + FG_ENTRY_SET_FLIP_RATE, "VideoOut SetFlipRate", 0, 0 };
    for (k = 0; k < 6; k++) {
        hook_plan[3u + k] = (struct fg_hook_plan){ AGC_GOT_RVAS[k], syms.fn_agc[k],
            cave_va + FG_ENTRY_AGC_0 + (uint64_t)(k * 8u), "AGC driver", 0, 0 };
    }
    hook_plan[9] = (struct fg_hook_plan){ TAA2U_EXEC_VTABLE_RVA, base + TAA2U_EXEC_RVA,
        cave_va + FG_ENTRY_TAA2U_EXEC, "TAA2U::Execute", 0, 0 };
    hook_plan[10] = (struct fg_hook_plan){ PSSR_EXEC_VTABLE_RVA, base + PSSR_EXEC_RVA,
        cave_va + FG_ENTRY_PSSR_EXEC, "PSSR::Execute", 0, 0 };

    tx_st = fg_hook_transaction(hook_plan, 11u, fg_hook_proc_read,
                                fg_hook_proc_write, &hook_io,
                                &hook_fail, &rollback_failures);
    if (tx_st != 1) {
        if (tx_st < 0) {
            logmsg("ERROR", "fg_rt: transactional hook commit failed at %s (index %u); rollback verification FAILED for %u slot(s); do not continue this game session",
                   hook_fail < 11u ? hook_plan[hook_fail].name : "unknown",
                   (unsigned)hook_fail, (unsigned)rollback_failures);
        } else {
            logmsg("WARN", "fg_rt: transactional hook commit failed at %s (index %u); all changed/previously-installed hook pointers restored and verified",
                   hook_fail < 11u ? hook_plan[hook_fail].name : "unknown",
                   (unsigned)hook_fail);
        }
        return tx_st < 0 ? -1 : 0;
    }

    for (k = 0; k < 11; k++) {
        if (!hook_plan[k].was_hooked)
            all_already = 0;
        logmsg("OK", "fg_rt: transaction verified %s RVA=0x%08x state=%s",
               hook_plan[k].name, hook_plan[k].rva,
               hook_plan[k].was_hooked ? "already installed" : "newly installed");
    }
    if (all_already && already)
        *already = 1;
    logmsg("OK", "fg_rt: transactional hook commit complete; VideoOut 3/3, AGC 6/6, upscalers 2/2");
    return 1;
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
static void wait_and_dump_fg_runtime(uint32_t pid, uint64_t base) {
    (void)pid; (void)base;
}
#endif
