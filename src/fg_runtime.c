/* NativeFG final test candidate: upstream v1.32 timing/MCFG features with dual-surface ownership. */
/* fg_runtime.c -- position-independent C runtime injected into GTAVI's .text
 * tail cave for Frame Generation (Stage 3A: AGC call profiling, SetFlipRate
 * tracking, and live buf[2] SubmitFlip verification). */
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

#define FG_SURFACE_SIZE 0x02000000ull
#define FG_SHARED_OFFSET 0x01fe0200ull

enum fg_surface_state {
    FG_SURFACE_FREE = 0u,
    FG_SURFACE_WRITING = 1u,
    FG_SURFACE_GPU_BUSY = 2u,
    FG_SURFACE_PACING_SUBMIT = 3u,
    FG_SURFACE_DISPLAY_PENDING = 4u,
    FG_SURFACE_DISPLAY_ACTIVE = 5u,
    FG_SURFACE_RETIRED = 6u,
    FG_SURFACE_DROP_WAIT = 7u
};

struct fg_surface_state_data {
    volatile uint64_t ctrl;
    uint64_t frame_ts_us;
    uint64_t base_real_ts;
    int64_t flip_arg;
    uint64_t submit_count;
    uint64_t last_count;
    uint32_t buf_idx;
    uint32_t reserved;
};

struct fg_shared_state {
    struct fg_surface_state_data surface[2];
};

_Static_assert(sizeof(struct fg_shared_state) <= 0x200u,
               "NativeFG surface ownership state exceeds reserved scratch window");

static inline uint64_t fg_surface_ctrl(uint32_t seq, uint32_t state) {
    return ((uint64_t)seq << 32) | (uint64_t)state;
}

static inline uint32_t fg_surface_seq(uint64_t ctrl) {
    return (uint32_t)(ctrl >> 32);
}

static inline uint32_t fg_surface_state(uint64_t ctrl) {
    return (uint32_t)ctrl;
}

static inline int fg_fence_reached(uint32_t done, uint32_t target) {
    return (int32_t)(done - target) >= 0;
}

static inline struct fg_shared_state *fg_shared(struct fg_rt_ctx *c) {
    return (struct fg_shared_state *)(uintptr_t)(c->fg_buf_va + FG_SHARED_OFFSET);
}

static void fg_update_display_retirement(struct fg_surface_state_data *sf,
                                         uint64_t count, uint32_t pending,
                                         uint32_t cur_buf) {
    uint64_t ctrl = __atomic_load_n(&sf->ctrl, __ATOMIC_ACQUIRE);
    uint32_t seq = fg_surface_seq(ctrl);
    uint32_t state = fg_surface_state(ctrl);
    uint32_t idx = sf->buf_idx;
    uint64_t desired;

    if (cur_buf > 3u)
        return;

    if (state == FG_SURFACE_DISPLAY_PENDING) {
        if (cur_buf == idx && count > sf->submit_count) {
            sf->last_count = count;
            desired = fg_surface_ctrl(seq, FG_SURFACE_DISPLAY_ACTIVE);
            (void)__atomic_compare_exchange_n(&sf->ctrl, &ctrl, desired, 0,
                                               __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
        } else if (cur_buf != idx && pending == 0u && count > sf->submit_count) {
            desired = fg_surface_ctrl(seq, FG_SURFACE_RETIRED);
            (void)__atomic_compare_exchange_n(&sf->ctrl, &ctrl, desired, 0,
                                               __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
        }
    } else if (state == FG_SURFACE_DISPLAY_ACTIVE) {
        if (cur_buf == idx) {
            sf->last_count = count;
        } else if (count > sf->last_count) {
            desired = fg_surface_ctrl(seq, FG_SURFACE_RETIRED);
            (void)__atomic_compare_exchange_n(&sf->ctrl, &ctrl, desired, 0,
                                               __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
        }
    }
}


#define STR_HELPER(x) #x
#define STR(x) STR_HELPER(x)

/* Offsets from fg_entry_table (FG_RT_CAVE_RVA) to syms/ctx fields */
#define AGC_SYM_DELTA(i)    ((FG_RT_SYMS_RVA - FG_RT_CAVE_RVA) + 0x60 + ((i) * 8))
#define AGC_CNT_DELTA(i)    ((FG_RT_CTX_RVA  - FG_RT_CAVE_RVA) + 0xc0 + ((i) * 4))
#define EXEC_CNT_DELTA      ((FG_RT_CTX_RVA  - FG_RT_CAVE_RVA) + 0x34)
#define AGC_CAP_DELTA(i)    ((FG_RT_CTX_RVA  - FG_RT_CAVE_RVA) + 0xe0 + ((i) * 4))
#define AGC_ARGS_DELTA(i,a) ((FG_RT_CTX_RVA  - FG_RT_CAVE_RVA) + 0xe8 + ((i) * 48) + ((a) * 8))
#define AGC_STR_DELTA(i,q)  ((FG_RT_CTX_RVA  - FG_RT_CAVE_RVA) + 0x148 + ((i) * 64) + ((q) * 8))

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
    "  jmp fg_agc_stub_0\n"
    "  .p2align 3\n"
    "  jmp fg_agc_stub_1\n"
    "  .p2align 3\n"
    "  jmp fg_agc_stub_2\n"
    "  .p2align 3\n"
    "  jmp fg_agc_stub_3\n"
    "  .p2align 3\n"
    "  jmp fg_agc_stub_4\n"
    "  .p2align 3\n"
    "  jmp fg_agc_stub_5\n"
    "  .p2align 3\n"
    ".previous\n"
);

/* Signature-agnostic, XOM-safe tail-call counter stubs for the 6 libSceAgcDriver
 * GOT slots. Clobbers ONLY r11 (caller-saved scratch); preserves all args/XMM/stack. */
#define DEFINE_AGC_STUB(i) \
    __asm__( \
        ".text\n" \
        "fg_agc_stub_" #i ":\n" \
        "  lea fg_entry_table(%rip), %r11\n" \
        "  incl " STR(AGC_CNT_DELTA(i)) "(%r11)\n" \
        "  jmp *" STR(AGC_SYM_DELTA(i)) "(%r11)\n" \
    )

#define DEFINE_AGC_CAP_STUB(i, ptr_reg) \
    __asm__( \
        ".text\n" \
        "fg_agc_stub_" #i ":\n" \
        "  lea fg_entry_table(%rip), %r11\n" \
        "  incl " STR(AGC_CNT_DELTA(i)) "(%r11)\n" \
        "  cmpl $30, " STR(EXEC_CNT_DELTA) "(%r11)\n" \
        "  jb 1f\n" \
        "  cmpl $0, " STR(AGC_CAP_DELTA(i)) "(%r11)\n" \
        "  jne 1f\n" \
        "  movl $1, " STR(AGC_CAP_DELTA(i)) "(%r11)\n" \
        "  movq %rdi, " STR(AGC_ARGS_DELTA(i, 0)) "(%r11)\n" \
        "  movq %rsi, " STR(AGC_ARGS_DELTA(i, 1)) "(%r11)\n" \
        "  movq %rdx, " STR(AGC_ARGS_DELTA(i, 2)) "(%r11)\n" \
        "  movq %rcx, " STR(AGC_ARGS_DELTA(i, 3)) "(%r11)\n" \
        "  movq %r8,  " STR(AGC_ARGS_DELTA(i, 4)) "(%r11)\n" \
        "  movq %r9,  " STR(AGC_ARGS_DELTA(i, 5)) "(%r11)\n" \
        "  testq " ptr_reg ", " ptr_reg "\n" \
        "  jz 1f\n" \
        "  movq 0x00(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 0)) "(%r11)\n" \
        "  movq 0x08(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 1)) "(%r11)\n" \
        "  movq 0x10(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 2)) "(%r11)\n" \
        "  movq 0x18(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 3)) "(%r11)\n" \
        "  movq 0x20(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 4)) "(%r11)\n" \
        "  movq 0x28(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 5)) "(%r11)\n" \
        "  movq 0x30(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 6)) "(%r11)\n" \
        "  movq 0x38(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 7)) "(%r11)\n" \
        "1:\n" \
        "  jmp *" STR(AGC_SYM_DELTA(i)) "(%r11)\n" \
    )

DEFINE_AGC_CAP_STUB(0, "%rdi");
DEFINE_AGC_CAP_STUB(1, "%rsi");
DEFINE_AGC_STUB(2);
DEFINE_AGC_STUB(3);
DEFINE_AGC_STUB(4);
DEFINE_AGC_STUB(5);

/* PS5 .text is execute-only (XOM): compute pointers via LEA + immediate,
 * never reading data from .text. */
static inline const struct fg_rt_syms *fg_syms(void) {
    uintptr_t cave_va;
    __asm__("lea fg_entry_table(%%rip), %0" : "=r"(cave_va));
    return (const struct fg_rt_syms *)(cave_va + (uint64_t)(FG_RT_SYMS_RVA - FG_RT_CAVE_RVA));
}

static inline struct fg_rt_ctx *fg_ctx(void) {
    uintptr_t cave_va;
    __asm__("lea fg_entry_table(%%rip), %0" : "=r"(cave_va));
    return (struct fg_rt_ctx *)(cave_va + (uint64_t)(FG_RT_CTX_RVA - FG_RT_CAVE_RVA));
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
    uint32_t rate = __atomic_load_n(&c->game_flip_rate, __ATOMIC_RELAXED);
    if (rate == 3u || rate == 1u)
        return 33367u; /* 30 -> 60 FPS on 59.94/119.88 Hz HDMI */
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

static void pace_game_frame(const struct fg_rt_syms *s, struct fg_rt_ctx *c, uint64_t *now_io) {
    uint64_t now = *now_io;
    uint32_t target_us = target_frame_us(c);
    if (!c->pace_started || c->pace_thr_rc != 0 || !c->last_exec_us ||
        !s->fn_usleep || !s->fn_proc_time_us)
        return;
    fn_usleep_t do_usleep = (fn_usleep_t)(uintptr_t)s->fn_usleep;
    fn_proc_time_us_t get_time = (fn_proc_time_us_t)(uintptr_t)s->fn_proc_time_us;
    uint64_t next_us = c->last_exec_us + (uint64_t)target_us;
    if (now >= next_us || (next_us - now) > 50000ull)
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
    *now_io = now;
}

static void *fg_pace_thread(void *arg) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    struct fg_shared_state *shared = fg_shared(c);
    fn_usleep_t do_usleep = (fn_usleep_t)(uintptr_t)s->fn_usleep;
    fn_proc_time_us_t get_time = (fn_proc_time_us_t)(uintptr_t)s->fn_proc_time_us;
    fn_get_flip_st_t get_fst = (fn_get_flip_st_t)(uintptr_t)s->fn_get_flip_st;
    fn_submit_flip_t sub_flip = (fn_submit_flip_t)(uintptr_t)s->fn_submit_flip;
    volatile uint32_t *fence = (volatile uint32_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0100ull);
    uint64_t last_real_ts = 0ull;
    uint64_t last_fg_flip_us = 0ull;
    uint64_t pll_anchor_count = 0ull, pll_anchor_proc = 0ull;
    uint32_t pll_period_us = 0u, pll_nominal_us = 0u;
    int pll_anchor_class = -1, pll_valid = 0;
    (void)arg;

    for (;;) {
        uint64_t now = get_time();
        uint64_t st[16];
        uint64_t vo_count = 0ull, vo_proc = 0ull;
        uint32_t pending = 0u, cur_buf = 0xffffffffu;
        uint32_t fv = __atomic_load_n(fence, __ATOMIC_ACQUIRE);
        uint32_t nominal = target_frame_us(c);
        int status_ok = 0;
        int cur_class = -1;
        int i;

        c->gpu_done_seq = fv;
        for (i = 0; i < 16; i++) st[i] = 0;
        if (c->vo_handle > 0 && get_fst(c->vo_handle, st) == 0) {
            status_ok = 1;
            vo_count = st[0];
            vo_proc = st[1];
            pending = (uint32_t)(st[6] >> 32);
            cur_buf = (uint32_t)st[7];
            cur_class = (cur_buf <= 1u) ? 0 : ((cur_buf == 2u || cur_buf == 3u) ? 1 : -1);

            if (cur_buf == 0u || cur_buf == 1u) {
                __atomic_store_n(&c->last_real_buf, cur_buf, __ATOMIC_RELAXED);
                if (vo_proc > last_real_ts)
                    last_real_ts = vo_proc;
            }

            for (i = 0; i < 2; i++)
                fg_update_display_retirement(&shared->surface[i], vo_count, pending, cur_buf);

            /* Learn the actual two-refresh period to prevent fixed-clock phase drift. */
            if (!pll_valid || pll_nominal_us != nominal || cur_class < 0 ||
                vo_count < pll_anchor_count) {
                pll_anchor_count = vo_count;
                pll_anchor_proc = vo_proc;
                pll_anchor_class = cur_class;
                pll_period_us = nominal;
                pll_nominal_us = nominal;
                pll_valid = 1;
            } else if (cur_class == pll_anchor_class) {
                uint64_t dc = vo_count - pll_anchor_count;
                if (dc == 2ull) {
                    uint64_t dp = (vo_proc > pll_anchor_proc) ? (vo_proc - pll_anchor_proc) : 0ull;
                    if (dp >= (uint64_t)(nominal - 900u) &&
                        dp <= (uint64_t)(nominal + 900u)) {
                        pll_period_us = (uint32_t)(((uint64_t)pll_period_us * 7ull + dp) >> 3);
                        if (pll_period_us < nominal - 900u) pll_period_us = nominal - 900u;
                        if (pll_period_us > nominal + 900u) pll_period_us = nominal + 900u;
                    }
                    pll_anchor_count = vo_count;
                    pll_anchor_proc = vo_proc;
                    pll_anchor_class = cur_class;
                } else if (dc > 2ull) {
                    pll_anchor_count = vo_count;
                    pll_anchor_proc = vo_proc;
                    pll_anchor_class = cur_class;
                }
            }
        }

        /* Merge the game-thread's latest real-flip sample so a short status-poll
         * gap cannot hide a newer real frame from the per-surface late guard. */
        {
            uint64_t sampled_real_ts = __atomic_load_n(&c->frame_ts_us, __ATOMIC_ACQUIRE);
            if (sampled_real_ts > last_real_ts)
                last_real_ts = sampled_real_ts;
        }

        /* A timed-out job remains owned until its GPU EOP is visible. */
        for (i = 0; i < 2; i++) {
            struct fg_surface_state_data *sf = &shared->surface[i];
            uint64_t ctrl = __atomic_load_n(&sf->ctrl, __ATOMIC_ACQUIRE);
            if (fg_surface_state(ctrl) == FG_SURFACE_DROP_WAIT &&
                fg_fence_reached(fv, fg_surface_seq(ctrl))) {
                uint64_t desired = fg_surface_ctrl(fg_surface_seq(ctrl), FG_SURFACE_RETIRED);
                (void)__atomic_compare_exchange_n(&sf->ctrl, &ctrl, desired, 0,
                                                   __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
            }
        }

        /* Process the oldest unpublished GPU job first, preserving source order. */
        struct fg_surface_state_data *job = 0;
        uint64_t job_ctrl = 0ull;
        uint32_t job_seq = 0u;
        for (i = 0; i < 2; i++) {
            struct fg_surface_state_data *sf = &shared->surface[i];
            uint64_t ctrl = __atomic_load_n(&sf->ctrl, __ATOMIC_ACQUIRE);
            if (fg_surface_state(ctrl) == FG_SURFACE_GPU_BUSY ||
                fg_surface_state(ctrl) == FG_SURFACE_DROP_WAIT) {
                uint32_t seq = fg_surface_seq(ctrl);
                if (!job || (int32_t)(seq - job_seq) < 0) {
                    job = sf;
                    job_ctrl = ctrl;
                    job_seq = seq;
                }
            }
        }

        if (job && fg_surface_state(job_ctrl) == FG_SURFACE_DROP_WAIT) {
            /* Preserve dispatch order: do not pace a newer job until this EOP retires. */
            do_usleep(500u);
            continue;
        }

        if (job) {
            uint64_t start_us = job->frame_ts_us;
            int64_t flip_arg = job->flip_arg;
            int is_60hz = (__atomic_load_n(&c->game_flip_rate, __ATOMIC_RELAXED) == 1);
            /* Match upstream's dedicated 60 Hz cadence. The dual-surface
             * ownership machine remains unchanged; only the presentation
             * window/queue policy differs for this mode. */
            uint32_t frame_us = is_60hz ? nominal : (pll_period_us ? pll_period_us : nominal);
            uint32_t half_dt = frame_us >> 1;
            uint32_t lead_dt = is_60hz ? 0u :
                ((half_dt > 2000u) ? (half_dt - 2000u) : half_dt);
            uint64_t target_us = start_us + (uint64_t)lead_dt;
            uint64_t deadline_us;
            uint64_t base_real_ts = job->base_real_ts;
            uint32_t idx = job->buf_idx;

            /* Match upstream's monotonic presentation guard per generated surface:
             * never publish N-1+0.5 after real frame N has reached HDMI. */
            if (base_real_ts && last_real_ts > base_real_ts) {
                uint64_t desired = fg_fence_reached(fv, job_seq)
                    ? fg_surface_ctrl(job_seq, FG_SURFACE_RETIRED)
                    : fg_surface_ctrl(job_seq, FG_SURFACE_DROP_WAIT);
                (void)__atomic_compare_exchange_n(&job->ctrl, &job_ctrl, desired, 0,
                                                   __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
                c->fg_skip_cnt++;
                do_usleep(500u);
                continue;
            }

            if (base_real_ts && start_us >= base_real_ts &&
                (start_us - base_real_ts) < (uint64_t)frame_us)
                target_us = base_real_ts + (uint64_t)lead_dt;
            /* Upstream 60 Hz path gives each generated frame one 14.5 ms
             * presentation window measured from the real-frame timestamp. */
            deadline_us = is_60hz
                ? ((base_real_ts ? base_real_ts : start_us) + 14500ull)
                : (target_us + (uint64_t)frame_us);

            if (now >= deadline_us) {
                if (fg_fence_reached(fv, job_seq)) {
                    uint64_t desired = fg_surface_ctrl(job_seq, FG_SURFACE_RETIRED);
                    (void)__atomic_compare_exchange_n(&job->ctrl, &job_ctrl, desired, 0,
                                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
                } else {
                    uint64_t desired = fg_surface_ctrl(job_seq, FG_SURFACE_DROP_WAIT);
                    (void)__atomic_compare_exchange_n(&job->ctrl, &job_ctrl, desired, 0,
                                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
                }
                c->fg_skip_cnt++;
            } else if (status_ok && fg_fence_reached(fv, job_seq) &&
                       now >= target_us && cur_buf <= 3u &&
                       (is_60hz ? (pending == 0u) :
                        (((cur_buf <= 1u) && pending == 0u) ||
                         ((cur_buf == 2u || cur_buf == 3u) && pending == 1u)))) {
                uint64_t now_flip = get_time();
                uint64_t min_gap = (uint64_t)(frame_us >> 1);
                int32_t rc;
                if (last_fg_flip_us && now_flip > last_fg_flip_us &&
                    (now_flip - last_fg_flip_us) < min_gap) {
                    do_usleep(is_60hz ? 100u : 500u);
                    continue;
                }

                uint64_t st2[16];
                int k;
                for (k = 0; k < 16; k++) st2[k] = 0;
                if (get_fst(c->vo_handle, st2) == 0 &&
                    st2[0] == vo_count &&
                    (uint32_t)st2[7] == cur_buf &&
                    (uint32_t)(st2[6] >> 32) == pending) {
                    uint64_t expected = fg_surface_ctrl(job_seq, FG_SURFACE_GPU_BUSY);
                    uint64_t desired = fg_surface_ctrl(job_seq, FG_SURFACE_PACING_SUBMIT);
                    if (__atomic_compare_exchange_n(&job->ctrl, &expected, desired, 0,
                                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                        /* The per-surface lease covers only the API call. */
                        job->submit_count = st2[0];
                        job->last_count = st2[0];
                        rc = sub_flip(c->vo_handle, (int32_t)idx, 1, flip_arg);
                        c->test_flip_rc = rc;
                        if (rc == 0) {
                            __atomic_store_n(&job->ctrl,
                                             fg_surface_ctrl(job_seq, FG_SURFACE_DISPLAY_PENDING),
                                             __ATOMIC_RELEASE);
                            c->fg_flip_cnt++;
                            last_fg_flip_us = now_flip;
                        } else {
                            __atomic_store_n(&job->ctrl,
                                             fg_surface_ctrl(job_seq, FG_SURFACE_RETIRED),
                                             __ATOMIC_RELEASE);
                            c->fg_skip_cnt++;
                        }
                    }
                }
            }
        }

        /* While a 60 Hz job is waiting for its empty VideoOut queue,
         * poll at the upstream 100 us cadence; idle polling stays at 500 us. */
        do_usleep(job &&
                  __atomic_load_n(&c->game_flip_rate, __ATOMIC_RELAXED) == 1
                      ? 100u : 500u);
    }
    return 0;
}

static void submit_fg_job(const struct fg_rt_syms *s, struct fg_rt_ctx *c,
                          uint64_t now_us, int cur_buf, int64_t flip_arg,
                          uint64_t base_real_ts) {
    uint64_t scratch_va;
    uint32_t seq, slot, buf_idx;
    uint64_t cb_va;
    volatile uint32_t *cb;
    uint64_t src, dst;
    uint32_t rem, n;
    struct agc_submit_info info;
    struct fg_shared_state *shared;
    struct fg_surface_state_data *surface;
    uint64_t old_ctrl, writing_ctrl;
    fn_agc_compute_t submit_compute;

    if (!c->fg_buf_va || !(c->reg_state & 8u) || !s->fn_agc[1])
        return;

    if (cur_buf == 0 || cur_buf == 1)
        __atomic_store_n(&c->last_real_buf, (uint32_t)cur_buf, __ATOMIC_RELAXED);

    shared = fg_shared(c);
    if (!c->pace_started && c->exec_count >= 35u &&
        s->fn_pth_create && s->fn_usleep && s->fn_proc_time_us &&
        s->fn_get_flip_st && s->fn_submit_flip) {
        void *thr = 0;
        volatile uint32_t *fence = (volatile uint32_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0100ull);
        {
            volatile uint8_t *shared_bytes = (volatile uint8_t *)shared;
            uint32_t clear_i;
            for (clear_i = 0u; clear_i < (uint32_t)sizeof(*shared); clear_i++)
                shared_bytes[clear_i] = 0u;
        }
        *fence = 0u;
        if (s->shader_size > 0u && s->shader_size <= sizeof(s->shader_code)) {
            volatile uint8_t *sh_dst = (volatile uint8_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0800ull);
            uint32_t j;
            for (j = 0u; j < s->shader_size; j++)
                sh_dst[j] = s->shader_code[j];
            __asm__ volatile("sfence" ::: "memory");
        }
        c->pace_started = 1u;
        c->pace_thr_rc = ((fn_pth_create_t)(uintptr_t)s->fn_pth_create)(
            &thr, 0, fg_pace_thread, 0, s->thr_name);
        c->pace_thr_handle = (uint64_t)(uintptr_t)thr;
        if (c->pace_thr_rc == 0 && c->vo_handle > 0 && s->fn_set_flip_rate)
            ((fn_set_flip_rate_t)(uintptr_t)s->fn_set_flip_rate)(c->vo_handle, 0);
        return;
    }

    if (!c->pace_started || c->pace_thr_rc != 0)
        return;

    src = c->swap_bufs[__atomic_load_n(&c->last_real_buf, __ATOMIC_RELAXED) & 1u];
    if (!src)
        return;

    seq = __atomic_load_n(&c->pending_seq, __ATOMIC_ACQUIRE) + 1u;
    if (!seq)
        seq = 1u;
    slot = (seq & 1u) ? 0u : 1u;
    buf_idx = 2u + slot;
    surface = &shared->surface[slot];

    old_ctrl = __atomic_load_n(&surface->ctrl, __ATOMIC_ACQUIRE);
    if (fg_surface_state(old_ctrl) != FG_SURFACE_FREE &&
        fg_surface_state(old_ctrl) != FG_SURFACE_RETIRED)
        return;
    writing_ctrl = fg_surface_ctrl(seq, FG_SURFACE_WRITING);
    if (!__atomic_compare_exchange_n(&surface->ctrl, &old_ctrl, writing_ctrl, 0,
                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return;

    surface->buf_idx = buf_idx;
    surface->frame_ts_us = now_us;
    surface->base_real_ts = base_real_ts;
    surface->flip_arg = flip_arg;
    surface->submit_count = 0ull;
    surface->last_count = 0ull;

    scratch_va = c->fg_buf_va + 0x01fe0000ull;
    cb_va = scratch_va + ((seq & 1u) ? 0x2000ull : 0x1000ull);
    cb = (volatile uint32_t *)(uintptr_t)cb_va;
    dst = c->fg_buf_va + ((uint64_t)slot * FG_SURFACE_SIZE);
    n = 0u;

    if ((s->flags & 8u) && s->shader_size > 0u && c->swap_bufs[0] && c->swap_bufs[1]) {
        uint64_t sh_va = scratch_va + 0x0800ull;
        uint64_t desc_va = scratch_va + ((seq & 1u) ? 0x0600ull : 0x0500ull);
        volatile uint32_t *dt = (volatile uint32_t *)(uintptr_t)desc_va;
        const volatile uint32_t *vel_td = (const volatile uint32_t *)(uintptr_t)(scratch_va + 0x180ull);
        uint32_t curr_idx = __atomic_load_n(&c->last_real_buf, __ATOMIC_RELAXED) & 1u;
        uint32_t out_w = 3840u, out_h = 2160u;
        uint32_t inv_w = 0x39888889u, inv_h = 0x39f2b9d6u;
        uint32_t half_w = 0x44f00000u, half_h = 0x44870000u;
        uint32_t vel_w = 2112u, vel_h = 1188u, vel_ok = 0u;
        uint64_t stride = (c->swap_bufs[1] > c->swap_bufs[0])
            ? (c->swap_bufs[1] - c->swap_bufs[0])
            : (c->swap_bufs[0] - c->swap_bufs[1]);
        int j;

        /* Infer output mode from the registered real-buffer stride, matching upstream v1.32. */
        if (stride >= 0x00400000ull && stride < 0x00c00000ull) {
            out_w = 1920u; out_h = 1080u;
            inv_w = 0x3a088889u; inv_h = 0x3a72b9d6u;
            half_w = 0x44700000u; half_h = 0x44070000u;
        } else if (stride >= 0x00c00000ull && stride < 0x01800000ull) {
            out_w = 2560u; out_h = 1440u;
            inv_w = 0x39cccccdu; inv_h = 0x3a360b61u;
            half_w = 0x44a00000u; half_h = 0x44340000u;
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
        /* +0x80: velocity dimensions/validity and output bounds. */
        dt[32] = vel_w;
        dt[33] = vel_h;
        dt[34] = vel_ok;
        dt[35] = out_w - 1u;
        /* +0x90: output bounds and proportional HUD zones. */
        dt[36] = out_h - 1u;
        dt[37] = (out_h * 180u) / 2160u;
        dt[38] = (out_w * 820u) / 3840u;
        dt[39] = (out_h * 1580u) / 2160u;
        /* +0xa0: IEEE-754 1/output-size and half-output-size constants. */
        dt[40] = inv_w;
        dt[41] = inv_h;
        dt[42] = half_w;
        dt[43] = half_h;
        /* +0xb0: bottom-right HUD zone and center reticle exclusion. */
        dt[44] = (out_w * 3000u) / 3840u;
        dt[45] = (out_h * 1580u) / 2160u;
        dt[46] = (out_w >> 1) - 24u;
        dt[47] = (out_h >> 1) - 24u;

        cb[n++] = 0xc0027602u; cb[n++] = 0x0000020cu;
        cb[n++] = (uint32_t)(sh_va >> 8);
        cb[n++] = (uint32_t)(sh_va >> 40);
        cb[n++] = 0xc0027602u; cb[n++] = 0x00000212u;
        cb[n++] = 0xc02c01c7u;
        cb[n++] = 0x00000984u;
        cb[n++] = 0xc0017602u; cb[n++] = 0x00000228u;
        cb[n++] = 0x00000000u;
        cb[n++] = 0xc0037602u; cb[n++] = 0x00000207u;
        cb[n++] = 8u; cb[n++] = 8u; cb[n++] = 1u;
        cb[n++] = 0xc0037602u; cb[n++] = 0x00000215u;
        cb[n++] = 0x00000000u; cb[n++] = 0xffffffffu; cb[n++] = 0xffffffffu;
        cb[n++] = 0xc0027602u; cb[n++] = 0x00000219u;
        cb[n++] = 0xffffffffu; cb[n++] = 0xffffffffu;
        cb[n++] = 0xc0027602u; cb[n++] = 0x00000240u;
        cb[n++] = (uint32_t)(desc_va & 0xffffffffu);
        cb[n++] = (uint32_t)(desc_va >> 32);
        cb[n++] = 0xc0031502u;
        cb[n++] = (out_w + 7u) >> 3;
        cb[n++] = (out_h + 7u) >> 3;
        cb[n++] = 1u;
        cb[n++] = 0x00000005u;
    } else {
        rem = 0x01fe0000u;
        while (rem > 0u) {
            uint32_t chunk = (rem > 0x00100000u) ? 0x00100000u : rem;
            cb[n + 0u] = 0xc0055000u;
            cb[n + 1u] = 0x80000000u;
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
    submit_compute = (fn_agc_compute_t)(uintptr_t)s->fn_agc[1];
    c->gpu_rc1 = submit_compute(0x48u, &info);
    if (c->gpu_rc1 == 0) {
        __atomic_store_n(&c->pending_seq, seq, __ATOMIC_RELEASE);
        __atomic_store_n(&surface->ctrl, fg_surface_ctrl(seq, FG_SURFACE_GPU_BUSY),
                         __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(&surface->ctrl, fg_surface_ctrl(seq, FG_SURFACE_RETIRED),
                         __ATOMIC_RELEASE);
    }
}

static void record_upscaler_frame(const struct fg_rt_syms *s, struct fg_rt_ctx *c,
                                  uint32_t mode, void *ctx, void *params) {
    uint64_t now = 0;
    uint64_t prev_flip_ts = __atomic_load_n(&c->frame_ts_us, __ATOMIC_ACQUIRE);
    uint64_t wait_start;
    fn_proc_time_us_t get_time = (fn_proc_time_us_t)(uintptr_t)s->fn_proc_time_us;
    fn_get_flip_st_t get_fst = (fn_get_flip_st_t)(uintptr_t)s->fn_get_flip_st;
    fn_usleep_t do_usleep = (fn_usleep_t)(uintptr_t)s->fn_usleep;

    if (get_time)
        now = get_time();
    wait_start = now;
    c->exec_count++;
    c->exec_mode = mode;
    c->last_ctx_va = (uint64_t)(uintptr_t)ctx;
    c->last_params_va = (uint64_t)(uintptr_t)params;
    c->gpu_ctx_va = read_rage_gpu_ctx();

    if (c->vo_handle > 0 && get_fst) {
        uint64_t st[16];
        int i;
        /* Wait for the next real N-1 HDMI landing; pacing absorbs this bounded wait. */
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
            for (i = 0; i < 8; i++)
                c->flip_st_raw[i] = st[i];
            int cur_buf = (int)(st[7] & 0xffffffffu);
            uint64_t base_real_ts = 0ull;
            if (cur_buf == 2) {
                c->saw_buf2++;
            } else if (cur_buf == 0 || cur_buf == 1) {
                uint64_t previous_real_ts =
                    __atomic_load_n(&c->frame_ts_us, __ATOMIC_ACQUIRE);
                __atomic_store_n(&c->last_real_buf, (uint32_t)cur_buf, __ATOMIC_RELAXED);
                if (st[1] > previous_real_ts) {
                    base_real_ts = st[1];
                    __atomic_store_n(&c->frame_ts_us, base_real_ts, __ATOMIC_RELEASE);
                }
            }
            if (c->exec_count == 36u) {
                if (params) {
                    int j;
                    const uint64_t *p = (const uint64_t *)params;
                    for (j = 0; j < 8; j++) {
                        c->agc0_struct[j] = p[j];
                        c->agc1_struct[j] = p[j + 8];
                    }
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
            /* Once pacing is active, only dispatch from a newly landed real frame.
             * A stale N-2 sample (generated buffer or unchanged flip timestamp)
             * must not enqueue another FG job against the previous source frame. */
            if ((s->flags & 4u) && (c->reg_state & 8u) &&
                (!c->pace_started || base_real_ts != 0ull)) {
                submit_fg_job(s, c, now, cur_buf, (int64_t)st[3], base_real_ts);
            }
        }
    }

    if (get_time) {
        now = get_time();
        pace_game_frame(s, c, &now);
        if (c->last_exec_us && now > c->last_exec_us) {
            uint32_t dt = (uint32_t)(now - c->last_exec_us);
            c->last_dt_us = dt;
            c->avg_dt_us = c->avg_dt_us ? ((c->avg_dt_us * 7u + dt) >> 3) : dt;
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
        c->vo_handle = handle;
        c->swap_bufs[0] = b[0];
        c->swap_bufs[1] = b[4]; /* sizeof(SceVideoOutBuffers) == 32 bytes */
        c->reg_state |= 1u;

        if ((s->flags & 1u) && !c->fg_buf_va &&
            s->fn_alloc_dmem && s->fn_map_dmem && s->fn_dmem_size) {
            int64_t phys = 0;
            void *va = 0;
            uint64_t dmem_sz = ((fn_dmem_size_t)(uintptr_t)s->fn_dmem_size)();
            uint64_t buf_sz = 0x04000000ull; /* 64 MB: two contiguous 32 MB generated surfaces */
            fn_alloc_dmem_t alloc_dmem = (fn_alloc_dmem_t)(uintptr_t)s->fn_alloc_dmem;
            fn_map_dmem_t map_dmem = (fn_map_dmem_t)(uintptr_t)s->fn_map_dmem;

            c->fg_alloc_rc = alloc_dmem(0, (int64_t)dmem_sz, buf_sz, 0x200000ull, 3, &phys);
            if (c->fg_alloc_rc == 0) {
                c->reg_state |= 2u;
                /* prot 0x33 = CPU_RW | GPU_RW */
                c->fg_map_rc = map_dmem(&va, buf_sz, 0x33, 0, phys, 0x200000ull);
                if (c->fg_map_rc == 0 && va) {
                    uint64_t bufs4[16];
                    int i;
                    c->reg_state |= 4u;
                    c->fg_buf_phys = (uint64_t)phys;
                    c->fg_buf_va = (uint64_t)(uintptr_t)va;
                    for (i = 0; i < 8; i++)
                        bufs4[i] = b[i];
                    bufs4[8] = (uint64_t)(uintptr_t)va;
                    bufs4[9] = 0;
                    bufs4[10] = 0;
                    bufs4[11] = 0;
                    bufs4[12] = (uint64_t)(uintptr_t)va + FG_SURFACE_SIZE;
                    bufs4[13] = 0;
                    bufs4[14] = 0;
                    bufs4[15] = 0;
                    rc = orig(handle, set_idx, start_idx, bufs4, 4, attr, category, option);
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
    if ((s->flags & 4u) && c->pace_started && c->pace_thr_rc == 0 && rate > 0)
        rate = 0; /* unlock VideoOut to 120 Hz / VRR so 80 Hz FG flips fit */
    return ((fn_set_flip_rate_t)(uintptr_t)s->fn_set_flip_rate)(handle, rate);
}

__attribute__((used, visibility("hidden")))
void *fg_hook_taa2u_exec(void *out, void *ctx, void *params) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    record_upscaler_frame(s, c, 6u, ctx, params);
    return ((fn_upscaler_exec_t)(uintptr_t)s->fn_taa2u_exec)(out, ctx, params);
}

__attribute__((used, visibility("hidden")))
void *fg_hook_pssr_exec(void *out, void *ctx, void *params) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    record_upscaler_frame(s, c, 5u, ctx, params);
    return ((fn_upscaler_exec_t)(uintptr_t)s->fn_pssr_exec)(out, ctx, params);
}
