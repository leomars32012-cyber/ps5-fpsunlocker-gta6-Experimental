/* fg_runtime.h -- shared ABI between gtavi-unlockfps.elf and the injected
 * position-independent Frame Generation C runtime (fg_runtime.c). */
#pragma once
#include <stdint.h>

/* Fixed entry-table offsets inside FG_RUNTIME_BLOB (8-byte aligned tail jumps): */
#define FG_ENTRY_REG_BUFS2     0x00u
#define FG_ENTRY_SUBMIT_FLIP   0x08u
#define FG_ENTRY_TAA2U_EXEC    0x10u
#define FG_ENTRY_PSSR_EXEC     0x18u
#define FG_ENTRY_SET_FLIP_RATE 0x20u

/* Relocatable .text cave range (tail of PT_LOAD[0], 0x8f692dc..0x8f6c000).
 * FG_RT_CAVE_MAGIC is embedded as a 32-bit immediate in fg_runtime.c and patched
 * by gtavi-unlockfps.c to the dynamically discovered clean cave RVA (XOM-safe). */
#define FG_RT_CAVE_MIN_RVA     0x08f69300u
#define FG_RT_CAVE_END_RVA     0x08f6c000u
#define FG_RT_CAVE_CAPACITY    (FG_RT_CAVE_END_RVA - FG_RT_CAVE_MIN_RVA)
#define FG_RT_CAVE_MAGIC       0x7a5c9600u

/* Fixed RVAs in eboot.bin (RELRO padding + .bss): */
#define FG_RT_SYMS_RVA         0x0a3eda40u
#define FG_RT_CTX_RVA          0x0db60000u
#define FG_RT_POOL_RESERVE     0x04000000ull /* fork's 64 MB pool safety margin for upstream single surface */

#define FG_CTX_MAGIC           0x47465647u /* 'GVFG' */

/* Immutable function-pointer & config table placed in RELRO padding (0xa3eda40,
 * untouched by crt0 .bss zeroing). */
struct fg_rt_syms {
    uint32_t magic;            /* +0x00 */
    uint32_t flags;            /* +0x04: bit0=buf2, bit1=gpu_dma, bit2=pace, bit3=rdna2_cs */
    uint64_t base;             /* +0x08: eboot.bin map base */
    uint64_t fn_reg_bufs2;     /* +0x10: sceVideoOutRegisterBuffers2 */
    uint64_t fn_submit_flip;   /* +0x18: sceVideoOutSubmitFlip */
    uint64_t fn_taa2u_exec;    /* +0x20: TAA2U::Execute */
    uint64_t fn_pssr_exec;     /* +0x28: PSSR::Execute */
    uint64_t fn_alloc_dmem;    /* +0x30: sceKernelAllocateDirectMemory */
    uint64_t fn_map_dmem;      /* +0x38: sceKernelMapDirectMemory */
    uint64_t fn_dmem_size;     /* +0x40: sceKernelGetDirectMemorySize */
    uint64_t fn_proc_time_us;  /* +0x48: sceKernelGetProcessTime */
    uint64_t fn_get_flip_st;   /* +0x50: sceVideoOutGetFlipStatus */
    uint64_t fn_set_flip_rate; /* +0x58: sceVideoOutSetFlipRate */
    uint64_t fn_agc_compute;   /* +0x60: libSceAgcDriver async compute submit */
    uint64_t fn_pth_create;    /* +0x68: scePthreadCreate */
    uint64_t fn_usleep;        /* +0x70: sceKernelUsleep */
    char     thr_name[8];      /* +0x78: "fg_pace\0" */
    uint32_t out_w;            /* +0x80: swapchain output width (3840/2560/1920) */
    uint32_t out_h;            /* +0x84: swapchain output height (2160/1440/1080) */
    uint32_t inv_out_w_bits;   /* +0x88: IEEE-754 bits of 1.0f / out_w */
    uint32_t inv_out_h_bits;   /* +0x8c: IEEE-754 bits of 1.0f / out_h */
    uint32_t half_out_w_bits;  /* +0x90: IEEE-754 bits of 0.5f * out_w */
    uint32_t half_out_h_bits;  /* +0x94: IEEE-754 bits of 0.5f * out_h */
    uint32_t shader_size;      /* +0x98: PS5 Oberon gfx1013 shader size (<= 1024) */
    uint32_t reserved;         /* +0x9c */
    uint8_t  shader_code[1024];/* +0xa0..+0x49f: PS5 Oberon gfx1013 ISA binary */
};
_Static_assert(sizeof(struct fg_rt_syms) == 1184, "fg_rt_syms must be 1184 bytes");

/* Writable live telemetry & cross-thread state stored in the reserved relocation region.
 * 360 bytes; safe to be zero-initialized by the installer before hooks are enabled. */
struct fg_rt_ctx {
    uint32_t flip_count;       /* +0x00 */
    uint32_t last_flip_mode;   /* +0x04 */
    uint32_t last_buf_idx;     /* +0x08 */
    uint32_t last_dt_us;       /* +0x0c: exec-to-exec dt (us) */
    uint32_t avg_dt_us;        /* +0x10: EMA exec-to-exec dt (us) */
    uint32_t buf_idx_mask;     /* +0x14 */
    uint64_t last_exec_us;     /* +0x18 */
    int32_t  vo_handle;        /* +0x20 */
    uint32_t reg_state;        /* +0x24: bit0=seen,1=alloc,2=map,3=reg,4=enter */
    int32_t  fg_alloc_rc;      /* +0x28: AllocateDirectMemory rc */
    int32_t  fg_map_rc;        /* +0x2c: MapDirectMemory rc */
    int32_t  fg_buf_rc;        /* +0x30: RegisterBuffers2 rc for buf[2] */
    uint32_t exec_count;       /* +0x34 */
    uint64_t fg_buf_va;        /* +0x38: mapped 32 MB FG output buffer VA */
    uint64_t fg_buf_phys;      /* +0x40: direct memory physical offset */
    uint64_t swap_bufs[2];     /* +0x48: game's buf[0] & buf[1] VAs */
    uint32_t exec_mode;        /* +0x58: 6 = TAA2U, 5 = PSSR */
    int32_t  flip_st_rc;       /* +0x5c: sceVideoOutGetFlipStatus rc */
    uint64_t gpu_ctx_va;       /* +0x60: fs:[-0x28] RAGE AGC GPU context */
    int32_t  game_flip_rate;   /* +0x68: last rate passed to SetFlipRate */
    int32_t  test_flip_rc;     /* +0x6c: rc of last SubmitFlip(buf[2]) */
    uint64_t flip_st_raw[8];   /* +0x70..+0xaf: first 64B of SceVideoOutFlipStatus */
    int32_t  gpu_rc1;          /* +0xb0: last async compute submit rc */
    int32_t  pace_thr_rc;      /* +0xb4: scePthreadCreate rc */
    uint32_t fg_flip_cnt;      /* +0xb8: total paced buf[2] flips issued */
    uint32_t fg_skip_cnt;      /* +0xbc: skipped (queue busy / late / stalled) */
    uint32_t pending_seq;      /* +0xc0: monotonically increasing FG job seq (atomic) */
    uint32_t last_real_buf;    /* +0xc4: last non-buf2 swapchain index (0 or 1) */
    uint64_t frame_ts_us;      /* +0xc8: timestamp of last real upscaler frame */
    int64_t  pending_flip_arg; /* +0xd0: flipArg for next buf[2] flip */
    uint64_t pending_base_ts;  /* +0xd8: real frame N-1 flip ts (0 if not yet landed) */
    uint64_t last_real_flip_ts;/* +0xe0: last observed real flip ts on game thread */
    uint64_t pace_thr_handle;  /* +0xe8: ScePthread handle */
    uint32_t pace_started;     /* +0xf0: 1 once pacing thread spawned */
    uint32_t gpu_done_seq;     /* +0xf4: last observed GPU fence value */
    uint32_t saw_buf2;         /* +0xf8: count of FlipStatus polls with curBuf==2 */
    uint16_t swap_w;           /* +0xfc: actual registered swapchain width from RegisterBuffers2 */
    uint16_t swap_h;           /* +0xfe: actual registered swapchain height from RegisterBuffers2 */
    uint32_t skip_ring_fence;  /* +0x100: producer skipped because prior GPU fence did not retire */
    uint32_t skip_no_base_ts;  /* +0x104: no landed real-frame timestamp for a new FG job */
    uint32_t skip_gpu_fence;   /* +0x108: generated-frame GPU fence missed presentation deadline */
    uint32_t skip_no_videoout; /* +0x10c: VideoOut handle unavailable at presentation decision */
    uint32_t skip_velocity;    /* +0x110: velocity descriptor dimensions rejected */
    uint32_t skip_min_gap;     /* +0x114: minimum interval between generated flips not met */
    uint32_t skip_flip_status; /* +0x118: final GetFlipStatus call failed */
    uint32_t skip_late;        /* +0x11c: real frame N already landed */
    uint32_t skip_queue;       /* +0x120: VideoOut pending queue exceeded allowed depth */
    uint32_t skip_submit_rc;   /* +0x124: SubmitFlip(buf[2]) returned an error */
    uint32_t last_pacer_pending;   /* +0x128: upper 32 bits of final FlipStatus[6] */
    int32_t  last_pacer_cur_buf;   /* +0x12c: low 32 bits of final FlipStatus[7] */
    uint32_t last_pacer_late;      /* +0x130: final late-frame guard result */
    int32_t  last_pacer_flip_st_rc;/* +0x134: final GetFlipStatus return code */
    uint32_t last_pacer_fence;     /* +0x138: GPU fence value at presentation decision */
    uint32_t last_pacer_seq;       /* +0x13c: FG sequence at presentation decision */
    uint32_t skip_agc_submit;      /* +0x140: AGC async compute submission returned an error */
    uint32_t pacer_poll_ok;        /* +0x148: successful GetFlipStatus polls in pacer thread */
    uint32_t pacer_poll_err;       /* +0x14c: failed GetFlipStatus polls in pacer thread */
    uint32_t pacer_buf2;           /* +0x150: pacer polls observing current buffer 2 */
    uint32_t pacer_buf01;          /* +0x154: pacer polls observing current game buffer 0/1 */
    uint32_t pacer_buf_other;      /* +0x158: pacer polls observing any other current buffer */
    uint32_t fg_present_confirmed; /* +0x15c: accepted FG flip later observed as current buffer 2 */
    uint32_t fg_present_superseded;/* +0x160: accepted FG flip not observed before a newer accepted flip */
    uint32_t fg_present_waiting;   /* +0x164: one accepted FG flip awaiting buffer-2 observation */
};
_Static_assert(sizeof(struct fg_rt_ctx) == 360, "fg_rt_ctx must be 360 bytes");
