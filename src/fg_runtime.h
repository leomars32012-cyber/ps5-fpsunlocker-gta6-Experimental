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
#define FG_ENTRY_AGC_0         0x28u
#define FG_ENTRY_AGC_1         0x30u
#define FG_ENTRY_AGC_2         0x38u
#define FG_ENTRY_AGC_3         0x40u
#define FG_ENTRY_AGC_4         0x48u
#define FG_ENTRY_AGC_5         0x50u

/* Fixed RVAs in eboot.bin (PS5 .text is execute-only / XOM, so fg_runtime.c
 * computes syms/ctx addresses via LEA + immediate without reading .text). */
/* Verified 6,112-byte RX .text padding window after LOD3 and before 0x08f6c000. */
#define FG_RT_CAVE_RVA         0x08f6a820u
#define FG_RT_CAVE_END_RVA     0x08f6c000u
#define FG_RT_CAVE_CAPACITY    (FG_RT_CAVE_END_RVA - FG_RT_CAVE_RVA)
#define FG_RT_POOL_RESERVE     0x04000000ull /* two contiguous 32 MB NativeFG surfaces */
_Static_assert(FG_RT_CAVE_CAPACITY >= 4524u, "fg_rt cave must fit the measured runtime blob");
#define FG_RT_SYMS_RVA         0x0a3eda40u
#define FG_RT_CTX_RVA          0x0db60000u /* fork-safe unused tail after max active heap-array extent */

#define FG_CTX_MAGIC           0x47465647u /* 'GVFG' */

/* Immutable function-pointer table placed in RELRO padding (0xa3eda40,
 * untouched by crt0 .bss zeroing). */
struct fg_rt_syms {
    uint32_t magic;            /* +0x00 */
    uint32_t flags;            /* +0x04: bit0=buf2, bit1=gpu_dma, bit2=80hz_pace, bit3=rdna2_cs */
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
    uint64_t fn_agc[6];        /* +0x60..+0x8f: 6 libSceAgcDriver GOT targets */
    uint64_t fn_pth_create;    /* +0x90: scePthreadCreate */
    uint64_t fn_usleep;        /* +0x98: sceKernelUsleep */
    char     thr_name[8];      /* +0xa0: "fg_pace\0" */
    uint32_t shader_size;      /* +0xa8: PS5 Oberon gfx1013 shader size (<= 1024) */
    uint32_t reserved;         /* +0xac */
    uint8_t  shader_code[1024]; /* +0xb0..+0x4af: PS5 Oberon gfx1013 ISA binary */
};
_Static_assert(sizeof(struct fg_rt_syms) == 1200, "fg_rt_syms must be 1200 bytes");

/* Writable live telemetry stored in eboot .bss (0xdc86900, 512 bytes).
 * Safe to be zero-initialized by crt0 on boot. */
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
    uint64_t fg_buf_va;        /* +0x38: mapped 64 MB pair of 32 MB 4K FG output surfaces */
    uint64_t fg_buf_phys;      /* +0x40: direct memory physical offset */
    uint64_t swap_bufs[2];     /* +0x48: game's buf[0] & buf[1] VAs */
    uint32_t exec_mode;        /* +0x58: 6 = TAA2U, 5 = PSSR */
    int32_t  flip_st_rc;       /* +0x5c: sceVideoOutGetFlipStatus rc */
    uint64_t last_ctx_va;      /* +0x60 */
    uint64_t last_params_va;   /* +0x68 */
    uint64_t gpu_ctx_va;       /* +0x70: fs:[-0x28] RAGE AGC GPU context */
    int32_t  game_flip_rate;   /* +0x78: last rate passed to SetFlipRate */
    int32_t  test_flip_rc;     /* +0x7c: rc of test SubmitFlip(buf[2]) */
    uint64_t flip_st_raw[8];   /* +0x80..+0xbf: first 64B of SceVideoOutFlipStatus */
    uint32_t agc_calls[6];     /* +0xc0..+0xd7: call counts of 6 AGC GOT slots */
    uint32_t test_flip_cnt;    /* +0xd8: number of test buf[2] flips issued */
    uint32_t saw_buf2;         /* +0xdc: count of FlipStatus polls with curBuf==2 */
    uint32_t agc0_captured;    /* +0xe0: 1 once agc[0] args captured in 3D */
    uint32_t agc1_captured;    /* +0xe4: 1 once agc[1] args captured in 3D */
    uint64_t agc0_args[6];     /* +0xe8..+0x117: rdi..r9 of libSceAgcDriver slot 0 */
    uint64_t agc1_args[6];     /* +0x118..+0x147: rdi..r9 of libSceAgcDriver slot 1 */
    uint64_t agc0_struct[8];   /* +0x148..+0x187: live copy of *(rdi) in agc[0] */
    uint64_t agc1_struct[8];   /* +0x188..+0x1c7: live copy of *(rsi) in agc[1] */
    int32_t  gpu_rc1;          /* +0x1c8: last agc[1] submit rc */
    int32_t  pace_thr_rc;      /* +0x1cc: scePthreadCreate rc */
    uint32_t fg_flip_cnt;      /* +0x1d0: total paced buf[2] flips issued */
    uint32_t fg_skip_cnt;      /* +0x1d4: skipped (queue busy / timeout) */
    volatile uint32_t pending_seq; /* +0x1d8: monotonically increasing FG job seq */
    uint32_t last_real_buf;    /* +0x1dc: last non-buf2 swapchain index (0 or 1) */
    uint64_t frame_ts_us;      /* +0x1e0: timestamp of last real upscaler frame */
    int64_t  pending_flip_arg; /* +0x1e8: flipArg for next buf[2] flip */
    uint64_t pace_thr_handle;  /* +0x1f0: ScePthread handle */
    uint32_t pace_started;     /* +0x1f8: 1 once pacing thread spawned */
    uint32_t gpu_done_seq;     /* +0x1fc: last observed GPU fence value */
};
_Static_assert(sizeof(struct fg_rt_ctx) == 512, "fg_rt_ctx must be 512 bytes");
