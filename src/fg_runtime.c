/* fg_runtime.c -- position-independent C runtime injected into GTAVI's .text
 * tail cave for Frame Generation (RDNA2 MCFG compute shader + adaptive pacing). */
#include "fg_runtime.h"

typedef int32_t  (*fn_reg_bufs2_t)(int32_t, int32_t, int32_t, const void *, int32_t, const void *, int32_t, void *);
typedef int32_t  (*fn_submit_flip_t)(int32_t, int32_t, int32_t, int64_t);
typedef int32_t  (*fn_get_flip_st_t)(int32_t, void *);
typedef int32_t  (*fn_set_flip_rate_t)(int32_t, int32_t);
typedef void    *(*fn_upscaler_exec_t)(void *, void *, void *);
typedef int32_t  (*fn_alloc_dmem_t)(int64_t, int64_t, uint64_t, uint64_t, int32_t, int64_t *);
typedef int32_t  (*fn_map_dmem_t)(void **, uint64_t, int32_t, int32_t, int64_t, uint64_t);
typedef uint64_t (*fn_dmem_size_t)(void);
typedef uint64_t (*fn_proc_time_us_t)(void);
typedef int32_t  (*fn_agc_compute_t)(uint32_t pipe_id, const void *submit_info);
typedef int32_t  (*fn_pth_create_t)(void **, const void *, void *(*)(void *), void *, const char *);
typedef int32_t  (*fn_usleep_t)(uint32_t);

struct agc_submit_info {
    uint64_t cmd_va;
    uint32_t num_dwords;
    uint8_t  flags;
    uint8_t  pad[3];
};

#define STR_HELPER(x) #x
#define STR(x) STR_HELPER(x)

__asm__(
    ".section .text.entry,\"ax\",@progbits\n"
    ".p2align 3\n"
    "fg_entry_table:\n"
    "  jmp fg_hook_reg_bufs2\n"
    "  .p2align 3\n"
    "  jmp fg_hook_submit_flip\n"
    "  .p2align 3\n"
    "  jmp fg_hook_taa2u_exec\n"
    "  .p2align 3\n"
    "  jmp fg_hook_pssr_exec\n"
    "  .p2align 3\n"
    "  jmp fg_hook_set_flip_rate\n"
    "  .p2align 3\n"
    ".previous\n"
);

/* PS5 .text is execute-only (XOM): compute eboot base via LEA + patched 32-bit
 * cave RVA immediate without ever reading data from .text. */
static __attribute__((noinline)) uintptr_t fg_base(void) {
    uintptr_t cave_va;
    uint64_t cave_rva;
    __asm__("lea fg_entry_table(%%rip), %0\n\t"
            "movl $" STR(FG_RT_CAVE_MAGIC) ", %k1"
            : "=r"(cave_va), "=r"(cave_rva));
    return cave_va - cave_rva;
}

static inline const struct fg_rt_syms *fg_syms(void) {
    return (const struct fg_rt_syms *)(fg_base() + (uint64_t)FG_RT_SYMS_RVA);
}

static inline struct fg_rt_ctx *fg_ctx(void) {
    return (struct fg_rt_ctx *)(fg_base() + (uint64_t)FG_RT_CTX_RVA);
}

/* Pacer-only presentation telemetry: SubmitFlip success is not presentation proof. */
static inline void fg_track_pacer_status(struct fg_rt_ctx *c, int32_t rc,
                                         const uint64_t *st) {
    if (rc != 0) {
        __atomic_fetch_add(&c->pacer_poll_err, 1u, __ATOMIC_RELAXED);
        return;
    }
    __atomic_fetch_add(&c->pacer_poll_ok, 1u, __ATOMIC_RELAXED);
    uint32_t cb = (uint32_t)st[7];
    if (cb == 2u) {
        __atomic_fetch_add(&c->pacer_buf2, 1u, __ATOMIC_RELAXED);
        if (__atomic_exchange_n(&c->fg_present_waiting, 0u, __ATOMIC_ACQ_REL))
            __atomic_fetch_add(&c->fg_present_confirmed, 1u, __ATOMIC_RELAXED);
    } else if (cb == 0u || cb == 1u) {
        __atomic_fetch_add(&c->pacer_buf01, 1u, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&c->pacer_buf_other, 1u, __ATOMIC_RELAXED);
    }
}

static inline uint64_t read_rage_gpu_ctx(void) {
    uint64_t tls_base = 0;
    __asm__("movq %%fs:0, %0" : "=r"(tls_base));
    if (!tls_base)
        return 0;
    return *(const uint64_t *)(uintptr_t)(tls_base - 0x28u);
}

static inline void emit_release_mem(volatile uint32_t *p, uint64_t addr, uint32_t val) {
    p[0] = 0xc0064900u; /* PKT3_RELEASE_MEM, count=6 (8 dwords) */
    p[1] = 0x06000528u; /* EOP_TS + TC_WB/INV (exact GTAVI MEC template) */
    p[2] = 0x20010000u; /* DATA_SEL=1 (32-bit imm), DST_SEL=mem */
    p[3] = (uint32_t)(addr & 0xffffffffu);
    p[4] = (uint32_t)(addr >> 32);
    p[5] = val;
    p[6] = 0u;
    p[7] = 0u;
}

static inline uint32_t target_frame_us(const struct fg_rt_ctx *c) {
    int32_t rate = __atomic_load_n(&c->game_flip_rate, __ATOMIC_RELAXED);
    if (rate == 1 || rate == 3)
        return 33367u; /* 30 -> 60 FPS on 59.94/119.88 Hz HDMI (2 or 4 VBlanks = 33.367 ms) */
    return 25000u;     /* 40 -> 80 FPS */
}

static inline void fill_swap_tsharp(volatile uint32_t *t, uint64_t va,
                                    uint32_t out_w, uint32_t out_h) {
    uint32_t wm1 = out_w - 1u;
    uint32_t hm1 = out_h - 1u;
    t[0] = (uint32_t)(va >> 8);
    t[1] = 0x03200000u | ((wm1 & 3u) << 30) | (uint32_t)((va >> 40) & 0xffu);
    t[2] = ((wm1 >> 2) & 0xfffu) | ((hm1 & 0x3fffu) << 14);
    t[3] = 0x91b00facu; /* 2D, sw_mode=27, RGBA (R10G10B10A2_UNORM) */
    t[4] = 0u;
    t[5] = 0x00700000u;
    t[6] = 0u;
    t[7] = 0u;
}

static void pace_game_frame(const struct fg_rt_syms *s, struct fg_rt_ctx *c, uint64_t *now_io,
                            uint32_t q_entry, int q_snapshot_valid) {
    uint64_t now = *now_io;
    uint32_t target_us = target_frame_us(c);
    if (!__atomic_load_n(&c->pace_started, __ATOMIC_ACQUIRE) ||
        c->pace_thr_rc != 0 || !c->last_exec_us ||
        !s->fn_usleep || !s->fn_proc_time_us)
        return;
    fn_usleep_t do_usleep = (fn_usleep_t)(uintptr_t)s->fn_usleep;
    fn_proc_time_us_t get_time = (fn_proc_time_us_t)(uintptr_t)s->fn_proc_time_us;
    fn_get_flip_st_t get_fst = (fn_get_flip_st_t)(uintptr_t)s->fn_get_flip_st;
    int32_t vo_h = __atomic_load_n(&c->vo_handle, __ATOMIC_RELAXED);
    volatile uint32_t *drain_state = c->fg_buf_va
        ? (volatile uint32_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0104ull) : 0;
    uint64_t pre_sleep_dt = (now >= c->last_exec_us)
        ? (now - c->last_exec_us) : UINT64_MAX;
    uint64_t next_us = c->last_exec_us + (uint64_t)target_us;
    if (now < next_us && (next_us - now) > 50000ull)
        return;
    while (now < next_us) {
        uint64_t rem = next_us - now;
        if (rem > 2000ull)
            do_usleep((uint32_t)(rem - 1500ull));
        else if (rem > 300ull)
            do_usleep(200u);
        else
            __asm__ volatile("pause" ::: "memory");
        now = get_time();
    }

    /* Queue-aware recovery is deliberately gated by the pre-submit snapshot:
     * q_entry>0 here identifies a pending real game frame, not our own buf[2].
     * Never relax the pacer while the GPU has already exceeded the frame budget. */
    if (drain_state) {
        uint32_t state = *drain_state;
        uint32_t cooldown = state & 0xffu;
        uint32_t streak = (state >> 8) & 0xffu;
        int was_cooling = cooldown != 0u;
        if (cooldown) {
            cooldown--;
            if (!cooldown)
                streak = 0u;
        }
        if (!q_snapshot_valid || q_entry == 0u) {
            streak = 0u;
        } else if (!was_cooling && cooldown == 0u && pre_sleep_dt < 34000ull &&
                   vo_h > 0 && get_fst) {
            uint64_t drain_deadline = next_us + 8500ull;
            int poll_valid = 0;
            int drained = 0;
            while (now < drain_deadline) {
                uint64_t st[16];
                int i;
                for (i = 0; i < 16; i++) st[i] = 0;
                if (get_fst(vo_h, st) != 0)
                    break;
                poll_valid = 1;
                if ((uint32_t)(st[6] >> 32) == 0u) {
                    drained = 1;
                    break;
                }
                now = get_time();
                if (now >= drain_deadline)
                    break;
                do_usleep(250u);
                now = get_time();
            }
            if (drained) {
                streak = 0u;
            } else if (poll_valid) {
                if (streak < 0xffu)
                    streak++;
                if (streak >= 2u) {
                    cooldown = 12u;
                    streak = 0u;
                }
            } else {
                streak = 0u;
            }
        } else if (pre_sleep_dt >= 34000ull) {
            streak = 0u;
        }
        *drain_state = (cooldown & 0xffu) | ((streak & 0xffu) << 8);
    }
    *now_io = now;
}

static void *fg_pace_thread(void *arg) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    fn_usleep_t do_usleep = (fn_usleep_t)(uintptr_t)s->fn_usleep;
    fn_proc_time_us_t get_time = (fn_proc_time_us_t)(uintptr_t)s->fn_proc_time_us;
    fn_get_flip_st_t get_fst = (fn_get_flip_st_t)(uintptr_t)s->fn_get_flip_st;
    fn_submit_flip_t sub_flip = (fn_submit_flip_t)(uintptr_t)s->fn_submit_flip;
    volatile uint32_t *fence = (volatile uint32_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0100ull);
    uint32_t last_seq = 0u;
    uint64_t last_seen_real_ts = 0ull;
    uint64_t last_fg_flip_us = 0ull;
    (void)arg;

    for (;;) {
        uint32_t seq = __atomic_load_n(&c->pending_seq, __ATOMIC_ACQUIRE);
        int32_t vo_h = __atomic_load_n(&c->vo_handle, __ATOMIC_RELAXED);
        if (seq == last_seq) {
            if (vo_h > 0) {
                uint64_t st0[16];
                int k;
                for (k = 0; k < 16; k++) st0[k] = 0;
                int32_t poll_rc = get_fst(vo_h, st0);
                fg_track_pacer_status(c, poll_rc, st0);
                if (poll_rc == 0) {
                    int cb0 = (int)(st0[7] & 0xffffffffu);
                    if (cb0 == 0 || cb0 == 1) {
                        __atomic_store_n(&c->last_real_buf, (uint32_t)cb0, __ATOMIC_RELAXED);
                        if (st0[1] > last_seen_real_ts)
                            last_seen_real_ts = st0[1];
                    }
                }
            }
            do_usleep(500u);
            continue;
        }
        last_seq = seq;

        uint64_t start_us = c->frame_ts_us;
        uint64_t base_real_ts = c->pending_base_ts;
        int64_t flip_arg = c->pending_flip_arg;
        int32_t flip_rate = __atomic_load_n(&c->game_flip_rate, __ATOMIC_RELAXED);
        int is_60hz = (flip_rate == 1);
        uint32_t base_frame_us = target_frame_us(c);
        uint32_t avg_us = __atomic_load_n(&c->avg_dt_us, __ATOMIC_RELAXED);
        uint32_t frame_us = base_frame_us;
        if (!is_60hz && avg_us > base_frame_us)
            frame_us = (avg_us > 40000u) ? 40000u : avg_us;

        uint32_t half_dt = frame_us >> 1; /* 16683 us for 30->60, 12500+ us for 40->80/VRR */
        uint32_t margin_us = (flip_rate == 3) ? 2500u : 1200u;
        uint32_t lead_dt = is_60hz ? 0u : ((half_dt > margin_us) ? (half_dt - margin_us) : half_dt);

        if (base_real_ts > last_seen_real_ts)
            last_seen_real_ts = base_real_ts;

        uint64_t target_us = start_us + (uint64_t)lead_dt;
        if (!is_60hz && base_real_ts && start_us >= base_real_ts &&
            (start_us - base_real_ts) < (uint64_t)frame_us) {
            target_us = base_real_ts + (uint64_t)lead_dt;
        }
        uint64_t deadline_us = is_60hz
            ? ((base_real_ts ? base_real_ts : start_us) + 14500ull)
            : (target_us + (uint64_t)frame_us);

        uint64_t last_fst_poll_us = 0ull;
        uint32_t cur_pending = 1u;

        for (;;) {
            uint64_t now = get_time();
            uint32_t fv = *fence;
            __atomic_store_n(&c->gpu_done_seq, fv, __ATOMIC_RELAXED);

            if (vo_h > 0 && (!last_fst_poll_us || now >= last_fst_poll_us + 100ull ||
                             (fv >= seq && now >= target_us))) {
                uint64_t st0[16];
                int k;
                for (k = 0; k < 16; k++) st0[k] = 0;
                last_fst_poll_us = now;
                int32_t poll_rc = get_fst(vo_h, st0);
                fg_track_pacer_status(c, poll_rc, st0);
                if (poll_rc == 0) {
                    int cb0 = (int)(st0[7] & 0xffffffffu);
                    cur_pending = (uint32_t)(st0[6] >> 32);
                    if (cb0 == 0 || cb0 == 1) {
                        __atomic_store_n(&c->last_real_buf, (uint32_t)cb0, __ATOMIC_RELAXED);
                        if (st0[1] > last_seen_real_ts) {
                            last_seen_real_ts = st0[1];
                            if (!base_real_ts) {
                                /* Real frame N-1 landed after submit_fg_job (GPU spike):
                                 * anchor to N-1 instead of falsely marking N-1 as late. */
                                base_real_ts = st0[1];
                                if (!is_60hz) {
                                    target_us = base_real_ts + (uint64_t)lead_dt;
                                    deadline_us = target_us + (uint64_t)frame_us;
                                } else {
                                    deadline_us = base_real_ts + 14500ull;
                                }
                            }
                        }
                    }
                }
            }

            if (now >= deadline_us || (base_real_ts && last_seen_real_ts > base_real_ts))
                break;
            if (fv >= seq && now >= target_us && (!is_60hz || cur_pending == 0u))
                break;

            if (target_us > now + 1500ull)
                do_usleep(1000u);
            else if (target_us > now + 400ull)
                do_usleep(200u);
            else if (fv < seq || (is_60hz && cur_pending != 0u))
                do_usleep(100u);
            else
                __asm__ volatile("pause" ::: "memory");
        }

        uint32_t fence_now = *fence;
        __atomic_store_n(&c->last_pacer_pending, 0xffffffffu, __ATOMIC_RELAXED);
        __atomic_store_n(&c->last_pacer_cur_buf, -1, __ATOMIC_RELAXED);
        __atomic_store_n(&c->last_pacer_late, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&c->last_pacer_flip_st_rc, -1, __ATOMIC_RELAXED);
        __atomic_store_n(&c->last_pacer_fence, fence_now, __ATOMIC_RELAXED);
        __atomic_store_n(&c->last_pacer_seq, seq, __ATOMIC_RELAXED);
        if (fence_now >= seq && vo_h > 0) {
            const volatile uint32_t *dt_cur = (const volatile uint32_t *)(uintptr_t)(
                c->fg_buf_va + 0x01fe0000ull + ((seq & 1u) ? 0x0600ull : 0x0500ull));
            if (dt_cur[34] == 0u) {
                __atomic_fetch_add(&c->skip_velocity, 1u, __ATOMIC_RELAXED);
                __atomic_fetch_add(&c->fg_skip_cnt, 1u, __ATOMIC_RELAXED);
                continue;
            }
            uint64_t now_flip = get_time();
            uint64_t min_gap = (uint64_t)(frame_us / 2u);
            if (last_fg_flip_us && now_flip > last_fg_flip_us &&
                (now_flip - last_fg_flip_us) < min_gap) {
                __atomic_fetch_add(&c->skip_min_gap, 1u, __ATOMIC_RELAXED);
                __atomic_fetch_add(&c->fg_skip_cnt, 1u, __ATOMIC_RELAXED);
                continue;
            }
            uint64_t st[16];
            int i;
            int32_t fst_rc;
            for (i = 0; i < 16; i++) st[i] = 0;
            fst_rc = get_fst(vo_h, st);
            fg_track_pacer_status(c, fst_rc, st);
            __atomic_store_n(&c->last_pacer_flip_st_rc, fst_rc, __ATOMIC_RELAXED);
            if (fst_rc == 0) {
                int cb = (int)(st[7] & 0xffffffffu);
                uint32_t pending = (uint32_t)(st[6] >> 32);
                /* Strict monotonic guard: never flip (N-1)+0.5 if real frame N already landed */
                int late = ((cb == 0 || cb == 1) && base_real_ts && st[1] > base_real_ts);
                uint32_t max_pending = is_60hz ? 0u : 1u;
                __atomic_store_n(&c->last_pacer_cur_buf, cb, __ATOMIC_RELAXED);
                __atomic_store_n(&c->last_pacer_pending, pending, __ATOMIC_RELAXED);
                __atomic_store_n(&c->last_pacer_late, (uint32_t)late, __ATOMIC_RELAXED);
                if (!late && pending <= max_pending) {
                    int32_t rc = sub_flip(vo_h, 2, 1, flip_arg);
                    __atomic_store_n(&c->test_flip_rc, rc, __ATOMIC_RELAXED);
                    if (rc == 0) {
                        __atomic_fetch_add(&c->fg_flip_cnt, 1u, __ATOMIC_RELAXED);
                        if (__atomic_load_n(&c->fg_present_waiting, __ATOMIC_RELAXED))
                            __atomic_fetch_add(&c->fg_present_superseded, 1u, __ATOMIC_RELAXED);
                        __atomic_store_n(&c->fg_present_waiting, 1u, __ATOMIC_RELEASE);
                        last_fg_flip_us = now_flip;
                    } else {
                        __atomic_fetch_add(&c->skip_submit_rc, 1u, __ATOMIC_RELAXED);
                        __atomic_fetch_add(&c->fg_skip_cnt, 1u, __ATOMIC_RELAXED);
                    }
                } else if (late) {
                    __atomic_fetch_add(&c->skip_late, 1u, __ATOMIC_RELAXED);
                    __atomic_fetch_add(&c->fg_skip_cnt, 1u, __ATOMIC_RELAXED);
                } else {
                    __atomic_fetch_add(&c->skip_queue, 1u, __ATOMIC_RELAXED);
                    __atomic_fetch_add(&c->fg_skip_cnt, 1u, __ATOMIC_RELAXED);
                }
            } else {
                __atomic_fetch_add(&c->skip_flip_status, 1u, __ATOMIC_RELAXED);
                __atomic_fetch_add(&c->fg_skip_cnt, 1u, __ATOMIC_RELAXED);
            }
        } else {
            if (fence_now < seq)
                __atomic_fetch_add(&c->skip_gpu_fence, 1u, __ATOMIC_RELAXED);
            else
                __atomic_fetch_add(&c->skip_no_videoout, 1u, __ATOMIC_RELAXED);
            __atomic_fetch_add(&c->fg_skip_cnt, 1u, __ATOMIC_RELAXED);
        }
    }
    return 0;
}

static void submit_fg_job(const struct fg_rt_syms *s, struct fg_rt_ctx *c,
                          uint64_t now_us, int cur_buf, int64_t flip_arg,
                          uint64_t base_real_ts) {
    uint64_t scratch_va;
    uint32_t seq;
    uint64_t cb_va;
    volatile uint32_t *cb;
    volatile uint32_t *fence;
    uint64_t src, dst;
    uint32_t rem, n;
    struct agc_submit_info info;
    fn_agc_compute_t submit_compute;

    if (!c->fg_buf_va || !s->fn_agc_compute)
        return;

    if (cur_buf == 0 || cur_buf == 1)
        __atomic_store_n(&c->last_real_buf, (uint32_t)cur_buf, __ATOMIC_RELAXED);

    if (!__atomic_load_n(&c->pace_started, __ATOMIC_RELAXED) && c->exec_count >= 35u &&
        s->fn_pth_create && s->fn_usleep && s->fn_proc_time_us &&
        s->fn_get_flip_st && s->fn_submit_flip) {
        void *thr = 0;
        fence = (volatile uint32_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0100ull);
        *fence = 0u;
        *(volatile uint32_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0104ull) = 0u;
        if (s->shader_size > 0u && s->shader_size <= sizeof(s->shader_code)) {
            volatile uint8_t *sh_dst = (volatile uint8_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0800ull);
            uint32_t j;
            for (j = 0u; j < s->shader_size; j++)
                sh_dst[j] = s->shader_code[j];
            __asm__ volatile("sfence" ::: "memory");
        }
        c->pace_thr_rc = ((fn_pth_create_t)(uintptr_t)s->fn_pth_create)(
            &thr, 0, fg_pace_thread, 0, s->thr_name);
        c->pace_thr_handle = (uint64_t)(uintptr_t)thr;
        __atomic_store_n(&c->pace_started, 1u, __ATOMIC_RELEASE);
        if (c->pace_thr_rc == 0 && c->vo_handle > 0 && s->fn_set_flip_rate)
            ((fn_set_flip_rate_t)(uintptr_t)s->fn_set_flip_rate)(c->vo_handle, 0);
        return;
    }

    if (!__atomic_load_n(&c->pace_started, __ATOMIC_RELAXED) || c->pace_thr_rc != 0)
        return;

    uint32_t curr_idx = __atomic_load_n(&c->last_real_buf, __ATOMIC_RELAXED) & 1u;
    src = c->swap_bufs[curr_idx];
    if (!src)
        return;

    scratch_va = c->fg_buf_va + 0x01fe0000ull;
    fence = (volatile uint32_t *)(uintptr_t)(scratch_va + 0x0100ull);
    seq = __atomic_load_n(&c->pending_seq, __ATOMIC_RELAXED) + 1u;

    /* 2-slot ring buffer guard: ensure previous use of slot (seq - 2) finished on GPU */
    if (seq > 2u && *fence < seq - 2u) {
        uint32_t spins = 0u;
        while (*fence < seq - 2u && spins < 40u) {
            if (s->fn_usleep)
                ((fn_usleep_t)(uintptr_t)s->fn_usleep)(250u);
            else
                __asm__ volatile("pause" ::: "memory");
            spins++;
        }
        if (*fence < seq - 2u) {
            __atomic_fetch_add(&c->skip_ring_fence, 1u, __ATOMIC_RELAXED);
            __atomic_fetch_add(&c->fg_skip_cnt, 1u, __ATOMIC_RELAXED);
            return;
        }
    }

    /* 2-slot ring buffer at +0x1000 / +0x2000 (4 KB per slot) */
    cb_va = scratch_va + ((seq & 1u) ? 0x2000ull : 0x1000ull);
    cb = (volatile uint32_t *)(uintptr_t)cb_va;
    dst = c->fg_buf_va;
    n = 0u;

    if ((s->flags & 8u) && s->shader_size > 0u && c->swap_bufs[0] && c->swap_bufs[1]) {
        uint64_t sh_va = scratch_va + 0x0800ull; /* 256-byte aligned gfx1013 ISA */
        uint64_t desc_va = scratch_va + ((seq & 1u) ? 0x0600ull : 0x0500ull);
        volatile uint32_t *dt = (volatile uint32_t *)(uintptr_t)desc_va;
        const volatile uint32_t *vel_td = (const volatile uint32_t *)(uintptr_t)(scratch_va + 0x180ull);
        uint32_t out_w = c->swap_w ? (uint32_t)c->swap_w : 3840u;
        uint32_t out_h = c->swap_h ? (uint32_t)c->swap_h : 2160u;
        uint32_t inv_w = 0x39888889u, inv_h = 0x39f2b9d6u;
        uint32_t half_w = 0x44f00000u, half_h = 0x44870000u;
        uint32_t vel_w = 2112u, vel_h = 1188u, vel_ok = 0u;
        int j;

        if (out_w == 2560u && out_h == 1440u) {
            inv_w = 0x39cccccdu; inv_h = 0x3a360b61u;
            half_w = 0x44a00000u; half_h = 0x44340000u;
        } else if (out_w == 1920u && out_h == 1080u) {
            inv_w = 0x3a088889u; inv_h = 0x3a72b9d6u;
            half_w = 0x44700000u; half_h = 0x44070000u;
        } else {
            out_w = 3840u; out_h = 2160u;
        }

        fill_swap_tsharp(dt + 0,  c->swap_bufs[curr_idx], out_w, out_h);
        fill_swap_tsharp(dt + 8,  c->swap_bufs[curr_idx ^ 1u], out_w, out_h);
        fill_swap_tsharp(dt + 16, dst, out_w, out_h);
        for (j = 0; j < 8; j++)
            dt[24 + j] = vel_td[j];
        if (vel_td[0] != 0u) {
            uint32_t w = (((vel_td[2] & 0xfffu) << 2) | ((vel_td[1] >> 30) & 3u)) + 1u;
            uint32_t h = ((vel_td[2] >> 14) & 0x3fffu) + 1u;
            if (w >= 640u && w <= 3840u && h >= 360u && h <= 2160u) {
                vel_w = w;
                vel_h = h;
                vel_ok = 1u;
            }
        }
        /* +0x80: vel_w, vel_h, vel_ok, max_x */
        dt[32] = vel_w;
        dt[33] = vel_h;
        dt[34] = vel_ok;
        dt[35] = out_w - 1u;
        /* +0x90: max_y, hud_top_y, hud_mm_x, hud_mm_y (scaled proportionally from 4K) */
        dt[36] = out_h - 1u;
        dt[37] = (out_h * 180u) / 2160u;
        dt[38] = (out_w * 820u) / 3840u;
        dt[39] = (out_h * 1580u) / 2160u;
        /* +0xa0: IEEE-754 bits of 1/out_w, 1/out_h, 0.5*out_w, 0.5*out_h */
        dt[40] = inv_w;
        dt[41] = inv_h;
        dt[42] = half_w;
        dt[43] = half_h;
        /* +0xb0: hud_br_x, hud_br_y (bottom-right HUD/phone popup), ret_x0, ret_y0 */
        dt[44] = (out_w * 3000u) / 3840u;
        dt[45] = (out_h * 1580u) / 2160u;
        dt[46] = (out_w >> 1) - 24u;
        dt[47] = (out_h >> 1) - 24u;

        /* COMPUTE_PGM_LO / HI (sh_off 0x20c) */
        cb[n++] = 0xc0027602u; cb[n++] = 0x0000020cu;
        cb[n++] = (uint32_t)(sh_va >> 8);
        cb[n++] = (uint32_t)(sh_va >> 40);
        /* COMPUTE_PGM_RSRC1 / RSRC2 (sh_off 0x212) */
        cb[n++] = 0xc0027602u; cb[n++] = 0x00000212u;
        cb[n++] = 0xc02c01c7u; /* VGPRS=32(w64), SGPRS=64, FLOAT=0xc0, DX10_CLAMP, MEM_ORDERED, FWD_PROGRESS */
        cb[n++] = 0x00000984u; /* USER_SGPR=2, TGID_X_EN=1, TGID_Y_EN=1, TIDIG_COMP_CNT=1 (X,Y) */
        /* COMPUTE_PGM_RSRC3 (sh_off 0x228) */
        cb[n++] = 0xc0017602u; cb[n++] = 0x00000228u;
        cb[n++] = 0x00000000u;
        /* COMPUTE_NUM_THREAD_X / Y / Z (sh_off 0x207): 8x8x1 = Wave64 */
        cb[n++] = 0xc0037602u; cb[n++] = 0x00000207u;
        cb[n++] = 8u; cb[n++] = 8u; cb[n++] = 1u;
        /* COMPUTE_RESOURCE_LIMITS + STATIC_THREAD_MGMT_SE0..1 (sh_off 0x215) */
        cb[n++] = 0xc0037602u; cb[n++] = 0x00000215u;
        cb[n++] = 0x00000000u; cb[n++] = 0xffffffffu; cb[n++] = 0xffffffffu;
        /* COMPUTE_STATIC_THREAD_MGMT_SE2..3 (sh_off 0x219) */
        cb[n++] = 0xc0027602u; cb[n++] = 0x00000219u;
        cb[n++] = 0xffffffffu; cb[n++] = 0xffffffffu;
        /* COMPUTE_USER_DATA_0..1 (sh_off 0x240): 64-bit ptr to descriptor table */
        cb[n++] = 0xc0027602u; cb[n++] = 0x00000240u;
        cb[n++] = (uint32_t)(desc_va & 0xffffffffu);
        cb[n++] = (uint32_t)(desc_va >> 32);
        /* PKT3_DISPATCH_DIRECT (opcode 0x15, count 3, shader_type=1) */
        cb[n++] = 0xc0031502u;
        cb[n++] = (out_w + 7u) >> 3;
        cb[n++] = (out_h + 7u) >> 3;
        cb[n++] = 1u;
        cb[n++] = 0x00000005u; /* COMPUTE_SHADER_EN | FORCE_START_AT_000 (Wave64) */
    } else {
        rem = 0x01fe0000u;
        while (rem > 0u) {
            uint32_t chunk = (rem > 0x00100000u) ? 0x00100000u : rem;
            cb[n + 0u] = 0xc0055000u; /* PKT3_DMA_DATA, count=5 (7 dwords) */
            cb[n + 1u] = 0x80000000u; /* CP_SYNC=1, SRC_SEL=L2(0), DST_SEL=L2(0) */
            cb[n + 2u] = (uint32_t)(src & 0xffffffffu);
            cb[n + 3u] = (uint32_t)(src >> 32);
            cb[n + 4u] = (uint32_t)(dst & 0xffffffffu);
            cb[n + 5u] = (uint32_t)(dst >> 32);
            cb[n + 6u] = chunk;
            n += 7u;
            src += chunk;
            dst += chunk;
            rem -= chunk;
        }
    }
    emit_release_mem(cb + n, scratch_va + 0x100u, seq);
    n += 8u;
    __asm__ volatile("sfence" ::: "memory");

    info.cmd_va = cb_va;
    info.num_dwords = n;
    info.flags = 0u;
    info.pad[0] = 0u; info.pad[1] = 0u; info.pad[2] = 0u;
    submit_compute = (fn_agc_compute_t)(uintptr_t)s->fn_agc_compute;
    c->gpu_rc1 = submit_compute(0x48u, &info);
    if (c->gpu_rc1 == 0) {
        c->frame_ts_us = now_us;
        c->pending_flip_arg = flip_arg;
        c->pending_base_ts = base_real_ts;
        __atomic_store_n(&c->pending_seq, seq, __ATOMIC_RELEASE);
    } else {
        __atomic_fetch_add(&c->skip_agc_submit, 1u, __ATOMIC_RELAXED);
        __atomic_fetch_add(&c->fg_skip_cnt, 1u, __ATOMIC_RELAXED);
    }
}

static void record_upscaler_frame(const struct fg_rt_syms *s, struct fg_rt_ctx *c,
                                  uint32_t mode, void *params) {
    uint64_t now = 0;
    uint32_t q_entry = 0u;
    int q_snapshot_valid = 0;
    fn_proc_time_us_t get_time = (fn_proc_time_us_t)(uintptr_t)s->fn_proc_time_us;
    fn_get_flip_st_t get_fst = (fn_get_flip_st_t)(uintptr_t)s->fn_get_flip_st;
    fn_usleep_t do_usleep = (fn_usleep_t)(uintptr_t)s->fn_usleep;

    if (get_time)
        now = get_time();
    c->exec_count++;
    c->exec_mode = mode;
    c->gpu_ctx_va = read_rage_gpu_ctx();

    if (c->vo_handle > 0 && get_fst) {
        uint64_t st[16];
        uint64_t prev_flip_ts = c->last_real_flip_ts;
        uint64_t wait_start = now;
        int i;

        /* Wait until real frame N-1 lands on HDMI so last_real_buf points to N-1 (never stale N-2).
         * 30->60 modes (rate 1/3) hold buf[2] for 16.68 ms so allow up to 14 ms (absorbed by
         * pace_game_frame's 33.37 ms sleep); 40->80/VRR (rate 2) caps at 6 ms. */
        int32_t flip_rate = __atomic_load_n(&c->game_flip_rate, __ATOMIC_RELAXED);
        uint64_t wait_limit_us = (flip_rate == 1 || flip_rate == 3) ? 14000ull : 6000ull;
        for (;;) {
            for (i = 0; i < 16; i++) st[i] = 0;
            c->flip_st_rc = get_fst(c->vo_handle, st);
            if (c->flip_st_rc != 0 || !prev_flip_ts || !get_time || !do_usleep)
                break;
            int cb_wait = (int)(st[7] & 0xffffffffu);
            if ((cb_wait == 0 || cb_wait == 1) && st[1] > prev_flip_ts)
                break;
            now = get_time();
            if (now <= wait_start || (now - wait_start) >= wait_limit_us)
                break;
            do_usleep(400u);
        }
        if (get_time)
            now = get_time();
        if (c->flip_st_rc == 0) {
            uint64_t base_real_ts = 0ull;
            for (i = 0; i < 8; i++)
                c->flip_st_raw[i] = st[i];
            int cur_buf = (int)(st[7] & 0xffffffffu);
            /* Only buf[0]/buf[1] proves the pending queue entry is a real game
             * frame. If buf[2] is current, it may be our prior generated flip. */
            if (cur_buf == 0 || cur_buf == 1) {
                q_entry = (uint32_t)(st[6] >> 32);
                q_snapshot_valid = 1;
            }
            if (cur_buf == 2) {
                c->saw_buf2++;
            } else if (cur_buf == 0 || cur_buf == 1) {
                __atomic_store_n(&c->last_real_buf, (uint32_t)cur_buf, __ATOMIC_RELAXED);
                if (st[1] > prev_flip_ts) {
                    c->last_real_flip_ts = st[1];
                    base_real_ts = st[1];
                } else if (!prev_flip_ts && st[1]) {
                    c->last_real_flip_ts = st[1];
                    base_real_ts = st[1];
                }
            }
            if (c->fg_buf_va && params) {
                uint64_t p5 = ((const uint64_t *)params)[5];
                if (p5 >= 0x100000000ull && p5 < 0x0000004000000000ull && (p5 & 7ull) == 0ull) {
                    uint64_t sub = *(const uint64_t *)(uintptr_t)(p5 + 8u);
                    if (sub >= 0x100000000ull && sub < 0x0000004000000000ull && (sub & 7ull) == 0ull) {
                        uint64_t tptr = *(const uint64_t *)(uintptr_t)(sub + 0x78u);
                        if (tptr >= 0x100000000ull && tptr < 0x0000004000000000ull && (tptr & 3ull) == 0ull) {
                            const uint32_t *td = (const uint32_t *)(uintptr_t)tptr;
                            volatile uint32_t *vd = (volatile uint32_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0180ull);
                            int j;
                            for (j = 0; j < 8; j++) vd[j] = td[j];
                        }
                    }
                }
            }
            if ((s->flags & 4u) && (c->reg_state & 8u)) {
                /* Never dispatch FG on stale N-2 if N-1 hasn't landed on HDMI yet
                 * (cur_buf == 2 or unchanged flip_ts would swap curr/prev backwards). */
                if (!__atomic_load_n(&c->pace_started, __ATOMIC_RELAXED) || base_real_ts != 0ull) {
                    submit_fg_job(s, c, now, cur_buf, (int64_t)st[3], base_real_ts);
                } else {
                    __atomic_fetch_add(&c->skip_no_base_ts, 1u, __ATOMIC_RELAXED);
                    __atomic_fetch_add(&c->fg_skip_cnt, 1u, __ATOMIC_RELAXED);
                }
            }
        }
    }

    if (get_time) {
        now = get_time();
        pace_game_frame(s, c, &now, q_entry, q_snapshot_valid);
        if (c->last_exec_us && now > c->last_exec_us) {
            uint32_t dt = (uint32_t)(now - c->last_exec_us);
            uint32_t prev_avg = __atomic_load_n(&c->avg_dt_us, __ATOMIC_RELAXED);
            uint32_t new_avg = prev_avg ? ((prev_avg * 7u + dt) >> 3) : dt;
            c->last_dt_us = dt;
            __atomic_store_n(&c->avg_dt_us, new_avg, __ATOMIC_RELAXED);
        }
        c->last_exec_us = now;
    }
}

__attribute__((used, visibility("hidden")))
int32_t fg_hook_reg_bufs2(int32_t handle, int32_t set_idx, int32_t start_idx,
                          const void *bufs, int32_t num, const void *attr,
                          int32_t category, void *option) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    fn_reg_bufs2_t orig = (fn_reg_bufs2_t)(uintptr_t)s->fn_reg_bufs2;
    int32_t rc;

    c->reg_state |= 0x10u;

    if (set_idx == 0 && start_idx == 0 && num == 2 && bufs) {
        const uint64_t *b = (const uint64_t *)bufs;
        __atomic_store_n(&c->vo_handle, handle, __ATOMIC_RELAXED);
        c->swap_bufs[0] = b[0];
        c->swap_bufs[1] = b[4]; /* sizeof(SceVideoOutBuffers) == 32 bytes */
        /* Infer actual swapchain resolution from swap[0]/swap[1] stride (no attr deref):
         * 4K = ~31.9 MB (0x01fe0000), 1440p = ~14.2 MB, 1080p = ~8.0 MB */
        c->swap_w = 3840u;
        c->swap_h = 2160u;
        if (b[0] && b[4]) {
            uint64_t diff = (b[4] > b[0]) ? (b[4] - b[0]) : (b[0] - b[4]);
            if (diff >= 0x00400000ull && diff < 0x00c00000ull) {
                c->swap_w = 1920u;
                c->swap_h = 1080u;
            } else if (diff >= 0x00c00000ull && diff < 0x01800000ull) {
                c->swap_w = 2560u;
                c->swap_h = 1440u;
            }
        }
        c->reg_state |= 1u;

        if ((s->flags & 1u) && !c->fg_buf_va &&
            s->fn_alloc_dmem && s->fn_map_dmem && s->fn_dmem_size) {
            int64_t phys = 0;
            void *va = 0;
            uint64_t dmem_sz = ((fn_dmem_size_t)(uintptr_t)s->fn_dmem_size)();
            uint64_t buf_sz = 0x02000000ull; /* 32 MB (>= 0x01fe0000 4K stride) */
            fn_alloc_dmem_t alloc_dmem = (fn_alloc_dmem_t)(uintptr_t)s->fn_alloc_dmem;
            fn_map_dmem_t map_dmem = (fn_map_dmem_t)(uintptr_t)s->fn_map_dmem;

            c->fg_alloc_rc = alloc_dmem(0, (int64_t)dmem_sz, buf_sz, 0x200000ull, 3, &phys);
            if (c->fg_alloc_rc == 0) {
                c->reg_state |= 2u;
                /* prot 0x33 = CPU_RW | GPU_RW */
                c->fg_map_rc = map_dmem(&va, buf_sz, 0x33, 0, phys, 0x200000ull);
                if (c->fg_map_rc == 0 && va) {
                    uint64_t bufs3[12];
                    int i;
                    c->reg_state |= 4u;
                    c->fg_buf_phys = (uint64_t)phys;
                    c->fg_buf_va = (uint64_t)(uintptr_t)va;
                    for (i = 0; i < 8; i++)
                        bufs3[i] = b[i];
                    bufs3[8] = (uint64_t)(uintptr_t)va;
                    bufs3[9] = 0;
                    bufs3[10] = 0;
                    bufs3[11] = 0;
                    rc = orig(handle, set_idx, start_idx, bufs3, 3, attr, category, option);
                    c->fg_buf_rc = rc;
                    if (rc >= 0) {
                        c->reg_state |= 8u;
                        return rc;
                    }
                }
            }
        }
    }

    return orig(handle, set_idx, start_idx, bufs, num, attr, category, option);
}

__attribute__((used, visibility("hidden")))
int32_t fg_hook_submit_flip(int32_t handle, int32_t buf_idx, int32_t flip_mode, int64_t flip_arg) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    c->flip_count++;
    c->last_buf_idx = (uint32_t)buf_idx;
    c->last_flip_mode = (uint32_t)flip_mode;
    if ((uint32_t)buf_idx < 32u)
        c->buf_idx_mask |= (1u << (uint32_t)buf_idx);
    return ((fn_submit_flip_t)(uintptr_t)s->fn_submit_flip)(handle, buf_idx, flip_mode, flip_arg);
}

__attribute__((used, visibility("hidden")))
int32_t fg_hook_set_flip_rate(int32_t handle, int32_t rate) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    __atomic_store_n(&c->game_flip_rate, rate, __ATOMIC_RELAXED);
    if ((s->flags & 4u) && __atomic_load_n(&c->pace_started, __ATOMIC_ACQUIRE) &&
        c->pace_thr_rc == 0 && rate > 0)
        rate = 0; /* unlock VideoOut to 120 Hz / VRR so 80 Hz FG flips fit */
    return ((fn_set_flip_rate_t)(uintptr_t)s->fn_set_flip_rate)(handle, rate);
}

__attribute__((used, visibility("hidden")))
void *fg_hook_taa2u_exec(void *out, void *ctx, void *params) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    record_upscaler_frame(s, c, 6u, params);
    return ((fn_upscaler_exec_t)(uintptr_t)s->fn_taa2u_exec)(out, ctx, params);
}

__attribute__((used, visibility("hidden")))
void *fg_hook_pssr_exec(void *out, void *ctx, void *params) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    record_upscaler_frame(s, c, 5u, params);
    return ((fn_upscaler_exec_t)(uintptr_t)s->fn_pssr_exec)(out, ctx, params);
}
