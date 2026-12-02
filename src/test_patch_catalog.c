/* Host-side regression checks for the guarded AppVer 01.002.001 patch catalog. */
#define main gtavi_payload_main
#include "gtavi-unlockfps.c"
#undef main

#include <stdio.h>
#include <string.h>

static int validate_group(const struct exact_patch_site *sites, size_t count) {
    size_t i, j;
    for (i = 0; i < count; i++) {
        uint64_t a0 = sites[i].rva;
        uint64_t a1 = a0 + sites[i].len;
        if (!sites[i].len || sites[i].len > sizeof(sites[i].original) ||
            sites[i].len > sizeof(sites[i].patch) ||
            !memcmp(sites[i].original, sites[i].patch, sites[i].len))
            return 0;
        for (j = 0; j < i; j++) {
            uint64_t b0 = sites[j].rva;
            uint64_t b1 = b0 + sites[j].len;
            if (a0 < b1 && b0 < a1)
                return 0;
        }
    }
    return 1;
}

static int code_cave_is_zero(const struct exact_patch_site *site) {
    size_t i;
    for (i = 0; i < site->len; i++)
        if (site->original[i] != 0)
            return 0;
    return 1;
}

struct fg_mock_memory {
    uint64_t values[3];
    uint32_t rvas[3];
    uint64_t expected[3];
    int writes;
    int fail_write_number;
    uint32_t block_restore_rva;
    uint32_t fail_read_rva;
};

static int fg_mock_index(struct fg_mock_memory *m, uint32_t rva) {
    int i;
    for (i = 0; i < 3; i++)
        if (m->rvas[i] == rva)
            return i;
    return -1;
}

static int fg_mock_read(void *opaque, uint32_t rva, uint64_t *value) {
    struct fg_mock_memory *m = (struct fg_mock_memory *)opaque;
    int i = fg_mock_index(m, rva);
    if (i < 0 || m->fail_read_rva == rva)
        return -1;
    *value = m->values[i];
    return 0;
}

static int fg_mock_write(void *opaque, uint32_t rva, uint64_t value) {
    struct fg_mock_memory *m = (struct fg_mock_memory *)opaque;
    int i = fg_mock_index(m, rva);
    if (i < 0)
        return -1;
    m->writes++;
    if (m->block_restore_rva == rva && value == m->expected[i] &&
        m->values[i] != m->expected[i])
        return -1;
    m->values[i] = value; /* emulate a write that can land even when rc fails */
    if (m->fail_write_number && m->writes == m->fail_write_number)
        return -1;
    return 0;
}

static void fg_mock_plan_init(struct fg_hook_plan plan[3], struct fg_mock_memory *m) {
    unsigned i;
    memset(m, 0, sizeof(*m));
    for (i = 0; i < 3; i++) {
        m->rvas[i] = 0x100u + i * 8u;
        m->expected[i] = 0x1000u + i;
        m->values[i] = m->expected[i];
        plan[i] = (struct fg_hook_plan){ m->rvas[i], m->expected[i],
            0x2000u + i, "mock", 0, 0 };
    }
}

static int test_fg_hook_transaction(void) {
    struct fg_hook_plan plan[3];
    struct fg_mock_memory m;
    size_t failed, rollback;
    int rc;
    unsigned i;

    /* Successful all-or-nothing commit. */
    fg_mock_plan_init(plan, &m);
    rc = fg_hook_transaction(plan, 3u, fg_mock_read, fg_mock_write,
                             &m, &failed, &rollback);
    if (rc != 1 || rollback || m.values[0] != 0x2000u ||
        m.values[1] != 0x2001u || m.values[2] != 0x2002u)
        return 0;

    /* A write that reports failure after landing must still be rolled back. */
    fg_mock_plan_init(plan, &m);
    m.fail_write_number = 2;
    rc = fg_hook_transaction(plan, 3u, fg_mock_read, fg_mock_write,
                             &m, &failed, &rollback);
    if (rc != 0 || failed != 1u || rollback ||
        m.values[0] != m.expected[0] || m.values[1] != m.expected[1] ||
        m.values[2] != m.expected[2])
        return 0;

    /* If rollback itself cannot restore a pointer, report a hard failure. */
    fg_mock_plan_init(plan, &m);
    m.fail_write_number = 2;
    m.block_restore_rva = 0x100u;
    rc = fg_hook_transaction(plan, 3u, fg_mock_read, fg_mock_write,
                             &m, &failed, &rollback);
    if (rc != -1 || failed != 1u || rollback != 1u ||
        m.values[0] == m.expected[0])
        return 0;

    /* A partial hook from an earlier attempt is restored if preflight rejects. */
    fg_mock_plan_init(plan, &m);
    m.values[0] = 0x2000u;
    m.values[2] = 0xdeadbeefu;
    rc = fg_hook_transaction(plan, 3u, fg_mock_read, fg_mock_write,
                             &m, &failed, &rollback);
    if (rc != 0 || failed != 2u || rollback ||
        m.values[0] != m.expected[0] || m.values[1] != m.expected[1] ||
        m.values[2] != 0xdeadbeefu || m.writes != 1)
        return 0;

    /* Preflight scans past a mismatch and restores a later partial hook. */
    fg_mock_plan_init(plan, &m);
    m.values[1] = 0xdeadbeefu;
    m.values[2] = 0x2002u;
    rc = fg_hook_transaction(plan, 3u, fg_mock_read, fg_mock_write,
                             &m, &failed, &rollback);
    if (rc != 0 || failed != 1u || rollback ||
        m.values[0] != m.expected[0] || m.values[1] != 0xdeadbeefu ||
        m.values[2] != m.expected[2] || m.writes != 1)
        return 0;

    /* An unreadable slot is an unknown state: restore known hooks but fail closed. */
    fg_mock_plan_init(plan, &m);
    m.fail_read_rva = 0x108u;
    m.values[2] = 0x2002u;
    rc = fg_hook_transaction(plan, 3u, fg_mock_read, fg_mock_write,
                             &m, &failed, &rollback);
    if (rc != -1 || failed != 1u || rollback ||
        m.values[2] != m.expected[2] || m.writes != 1)
        return 0;

    /* Idempotent complete installation performs no writes. */
    fg_mock_plan_init(plan, &m);
    for (i = 0; i < 3; i++)
        m.values[i] = 0x2000u + i;
    rc = fg_hook_transaction(plan, 3u, fg_mock_read, fg_mock_write,
                             &m, &failed, &rollback);
    if (rc != 1 || m.writes != 0)
        return 0;
    return 1;
}

int main(void) {
    if (!test_fg_hook_transaction()) {
        fprintf(stderr, "NativeFG transactional preflight/commit/rollback tests failed\\n");
        return 1;
    }

    /* fps=0 is an explicit stock mode; nonzero values retain the unlock path. */
    g_target_fps = 0u;
    if (!fps_stock_mode() || MIN_FPS != 0u) {
        fprintf(stderr, "FPS stock-mode validation failed\n");
        return 1;
    }
    g_target_fps = 60u;
    if (fps_stock_mode()) {
        fprintf(stderr, "FPS unlock-mode validation failed\n");
        return 1;
    }
    g_target_fps = 0u;
    g_fwtimer_floor_mode = 30u;
    if (!fps_stock_mode() || fwtimer_floor_bits() != 0x3d088889u || fwtimer_timestep_divisor() != 30u) {
        fprintf(stderr, "Independent 30 Hz fwTimer mode with native FPS cap validation failed\n");
        return 1;
    }
    g_target_fps = 60u;
    if (fps_stock_mode() || fwtimer_floor_bits() != 0x3d088889u || fwtimer_timestep_divisor() != 30u) {
        fprintf(stderr, "Independent 30 Hz fwTimer mode with custom FPS cap validation failed\n");
        return 1;
    }
    g_fwtimer_floor_mode = 0u;
    if (fwtimer_floor_bits() != 0x39aec33eu || fwtimer_timestep_divisor() != 3000u) {
        fprintf(stderr, "Default fwTimer mode regression validation failed\n");
        return 1;
    }
    g_target_fps = DEFAULT_FPS;

    if (sizeof(WEATHER_FIX_SITES) / sizeof(WEATHER_FIX_SITES[0]) != 2 ||
        !validate_group(WEATHER_FIX_SITES, 2) ||
        WEATHER_FIX_SITES[0].rva != 0x08f6a400u ||
        WEATHER_FIX_SITES[0].len != 506u ||
        !code_cave_is_zero(&WEATHER_FIX_SITES[0]) ||
        WEATHER_FIX_SITES[0].patch[0] != 0x80 ||
        WEATHER_FIX_SITES[0].patch[505] != 0xc3 ||
        WEATHER_FIX_SITES[1].rva != 0x0151bf25u ||
        WEATHER_FIX_SITES[1].len != 7u ||
        WEATHER_FIX_SITES[1].original[0] != 0x83 ||
        WEATHER_FIX_SITES[1].patch[0] != 0xe9) {
        fprintf(stderr, "Weather v3.3 patch catalog validation failed\n");
        return 1;
    }

    if (sizeof(FIRST_PERSON_SITES) / sizeof(FIRST_PERSON_SITES[0]) != 2 ||
        !validate_group(FIRST_PERSON_SITES, 2) ||
        FIRST_PERSON_SITES[0].rva != 0x08f692e0u ||
        FIRST_PERSON_SITES[0].len != 156u ||
        !code_cave_is_zero(&FIRST_PERSON_SITES[0]) ||
        FIRST_PERSON_SITES[0].patch[0] != 0x8b ||
        FIRST_PERSON_SITES[1].rva != 0x04bbe045u ||
        FIRST_PERSON_SITES[1].len != 19u ||
        FIRST_PERSON_SITES[1].original[0] != 0x80 ||
        FIRST_PERSON_SITES[1].patch[0] != 0xe9) {
        fprintf(stderr, "First-person patch catalog validation failed\n");
        return 1;
    }

    if (sizeof(SKIP_INTRO_SITES) / sizeof(SKIP_INTRO_SITES[0]) != 2 ||
        !validate_group(SKIP_INTRO_SITES, 2) ||
        SKIP_INTRO_SITES[0].rva != 0x04477f50u ||
        SKIP_INTRO_SITES[0].len != 16u ||
        SKIP_INTRO_SITES[0].original[0] != 0xe9 ||
        SKIP_INTRO_SITES[0].patch[0] != 0x81 ||
        SKIP_INTRO_SITES[1].rva != 0x04477f43u ||
        SKIP_INTRO_SITES[1].len != 9u ||
        SKIP_INTRO_SITES[1].original[0] != 0xcc ||
        SKIP_INTRO_SITES[1].patch[0] != 0xc7) {
        fprintf(stderr, "Skip-intro patch catalog validation failed\n");
        return 1;
    }

    if (sizeof(LOW_WATER_SITES) / sizeof(LOW_WATER_SITES[0]) != 1 ||
        !validate_group(LOW_WATER_SITES, 1) ||
        LOW_WATER_SITES[0].rva != 0x03f7424au ||
        LOW_WATER_SITES[0].len != 5u ||
        memcmp(LOW_WATER_SITES[0].original,
               (const uint8_t[]){0xc4,0xe2,0x73,0xf7,0xca}, 5) ||
        memcmp(LOW_WATER_SITES[0].patch,
               (const uint8_t[]){0x31,0xc9,0x90,0x90,0x90}, 5)) {
        fprintf(stderr, "Water FFT patch catalog validation failed\n");
        return 1;
    }

    /* SetSSAOQuality's five-byte MOV numerator is patched as a complete
     * instruction. The surrounding setter computes the final count and writes
     * it to the global on every invocation, so no runtime polling is needed. */
    if (sizeof(LOW_SSAO_SITES) / sizeof(LOW_SSAO_SITES[0]) != 1 ||
        !validate_group(LOW_SSAO_SITES, 1) ||
        LOW_SSAO_SITES[0].rva != 0x064e8d85u ||
        LOW_SSAO_SITES[0].len != 5u ||
        memcmp(LOW_SSAO_SITES[0].original,
               (const uint8_t[]){0xb8,0x0f,0x00,0x00,0x00}, 5) ||
        memcmp(LOW_SSAO_SITES[0].patch,
               (const uint8_t[]){0xb8,0x07,0x00,0x00,0x00}, 5)) {
        fprintf(stderr, "SSAO setter patch catalog validation failed\n");
        return 1;
    }


    /* New PPSA38500 01.002.001 graphics candidates: SSSR Tier 1 and
     * ParticleDensity scale. The latter patches ApplySettings and writes the
     * live float once; no periodic lock/polling is introduced. */
    {
        struct patch_bundle b;
        static const uint8_t sssr_patch[5] = {0xeb,0x19,0x90,0x90,0x90};
        static const uint8_t density_25_patch[16] = {
            0xb8,0x00,0x00,0x80,0x3e,0xc5,0xf9,0x6e,0xc0,
            0x89,0x05,0x60,0x77,0xa0,0x06,0x90
        };
        static const uint8_t density_100_patch[16] = {
            0xb8,0x00,0x00,0x80,0x3f,0xc5,0xf9,0x6e,0xc0,
            0x89,0x05,0x60,0x77,0xa0,0x06,0x90
        };
        g_res_pct = 0u;
        g_low_sssr = 1u;
        g_particle_density_pct = 25u;
        build_patches(&b);
        if (b.low_sssr.rva != 0x063344a2u || b.low_sssr.len != 5u ||
            b.low_sssr.ctx != LOW_SSSR_CTX ||
            memcmp(b.low_sssr.patch, sssr_patch, sizeof(sssr_patch))) {
            fprintf(stderr, "SSSR Tier 1 patch builder validation failed\n");
            return 1;
        }
        if (b.particle_density.rva != 0x03f73f91u ||
            b.particle_density.len != 16u ||
            b.particle_density.ctx != PARTICLE_DENSITY_CTX ||
            G_PARTICLE_DENSITY_RVA != 0x0a97b700u ||
            memcmp(b.particle_density.patch, density_25_patch, sizeof(density_25_patch))) {
            fprintf(stderr, "ParticleDensity 25%% patch builder validation failed\n");
            return 1;
        }
        g_particle_density_pct = 100u;
        build_patches(&b);
        if (memcmp(b.particle_density.patch, density_100_patch, sizeof(density_100_patch))) {
            fprintf(stderr, "ParticleDensity 100%% patch builder validation failed\n");
            return 1;
        }
        g_low_sssr = 1u;
        g_particle_density_pct = 0u;
        if (!need_early_freeze()) {
            fprintf(stderr, "low_sssr must request early freeze\n");
            return 1;
        }
        g_low_sssr = 0u;
        g_particle_density_pct = 25u;
        if (!need_early_freeze()) {
            fprintf(stderr, "particle_density_pct must request early freeze\n");
            return 1;
        }
        g_low_sssr = DEFAULT_LOW_SSSR;
        g_particle_density_pct = DEFAULT_PARTICLE_DENSITY_PCT;
        g_res_pct = DEFAULT_RES_PCT;
    }

    /* ShadowSoftShadows and LodScale also receive one-shot live-global
     * initialization because ApplySettings can bypass their writer blocks. */
    {
        struct patch_bundle b;
        static const uint8_t shadow_patch[6] = {
            0x31,0xc0,0x90,0x90,0x90,0x90
        };
        static const uint8_t lod_80_patch[16] = {
            0xb8,0xcd,0xcc,0x4c,0x3f,0xc5,0xf9,0x6e,
            0xc0,0x89,0x05,0xb2,0x29,0x82,0x09,0x90
        };
        static const uint8_t lod2_80_patch[16] = {
            0xb8,0xcd,0xcc,0x4c,0x3f,0xc5,0xf9,0x6e,
            0xc0,0x89,0x05,0xca,0x3c,0xff,0x06,0x90
        };
        static const uint8_t lod3_80_code[23] = {
            0xc5,0xf8,0x11,0x0d,0x00,0xc1,0x82,0x04,
            0xc7,0x05,0xf6,0xc0,0x82,0x04,0xcd,0xcc,0x4c,0x3f,
            0xe9,0xbd,0xc8,0x97,0xfa
        };
        static const uint8_t lod3_hook[8] = {
            0xe9,0x2f,0x37,0x68,0x05,0x90,0x90,0x90
        };
        static const uint8_t lod3_hook_original[8] = {
            0xc5,0xf8,0x11,0x0d,0x34,0xf8,0xea,0x09
        };
        static const uint8_t shadow_original[6] = {
            0x8b,0x80,0x68,0x05,0x00,0x00
        };
        g_low_shadows = 2u;
        g_lod_scale = 80u;
        build_patches(&b);
        if (G_SOFT_SHADOW_TIER_RVA != 0x0be86d14u ||
            b.low_shadows2.rva != 0x03f74350u ||
            b.low_shadows2.len != sizeof(shadow_patch) ||
            memcmp(b.low_shadows2.patch, shadow_patch, sizeof(shadow_patch)) ||
            b.low_shadows2_b.rva != 0x02f30370u ||
            b.low_shadows2_b.ctx != LOW_SHADOWS2_B_CTX ||
            memcmp(b.low_shadows2_b.ctx + CTX_OFF, shadow_original, sizeof(shadow_original)) ||
            memcmp(b.low_shadows2_b.patch, shadow_patch, sizeof(shadow_patch)) ||
            b.low_shadows2_c.rva != 0x04066c42u ||
            b.low_shadows2_c.ctx != LOW_SHADOWS2_C_CTX ||
            memcmp(b.low_shadows2_c.ctx + CTX_OFF, shadow_original, sizeof(shadow_original)) ||
            memcmp(b.low_shadows2_c.patch, shadow_patch, sizeof(shadow_patch))) {
            fprintf(stderr, "Soft-shadow writer-group validation failed\n");
            return 1;
        }
        if (G_LOD_SCALE_RVA != 0x0d796908u ||
            b.lod_scale.rva != 0x03f73f47u ||
            b.lod_scale.len != sizeof(lod_80_patch) ||
            float_bits((float)80u / 100.0f) != 0x3f4ccccdu ||
            memcmp(b.lod_scale.patch, lod_80_patch, sizeof(lod_80_patch)) ||
            b.lod_scale2.rva != 0x067a2c2fu ||
            b.lod_scale2.len != sizeof(lod2_80_patch) ||
            b.lod_scale2.ctx != LOD_SCALE2_CTX ||
            memcmp(b.lod_scale2.ctx + CTX_OFF,
                   (const uint8_t[]){0xc5,0xfa,0x59,0x05,0x2d,0x73,0x4d,0x03,
                                     0xc5,0xfa,0x11,0x05,0xc9,0x3c,0xff,0x06}, 16) ||
            memcmp(b.lod_scale2.patch, lod2_80_patch, sizeof(lod2_80_patch)) ||
            LOD_SCALE3_CODE_RVA != 0x08f6a800u ||
            b.lod_scale3_code.rva != LOD_SCALE3_CODE_RVA ||
            b.lod_scale3_code.len != sizeof(lod3_80_code) ||
            b.lod_scale3_code.ctx != LOD_SCALE3_CODE_CTX ||
            memcmp(b.lod_scale3_code.ctx, (const uint8_t[64]){0}, 64) ||
            memcmp(b.lod_scale3_code.patch, lod3_80_code, sizeof(lod3_80_code)) ||
            LOD_SCALE3_HOOK_RVA != 0x038e70ccu ||
            b.lod_scale3_hook.rva != LOD_SCALE3_HOOK_RVA ||
            b.lod_scale3_hook.len != sizeof(lod3_hook) ||
            b.lod_scale3_hook.ctx != LOD_SCALE3_HOOK_CTX ||
            memcmp(b.lod_scale3_hook.ctx + CTX_OFF,
                   lod3_hook_original, sizeof(lod3_hook_original)) ||
            memcmp(b.lod_scale3_hook.patch, lod3_hook, sizeof(lod3_hook))) {
            fprintf(stderr, "LOD scale writer-group validation failed\n");
            return 1;
        }
        if (!need_early_freeze()) {
            fprintf(stderr, "low_shadows/lod_scale must request early freeze\\n");
            return 1;
        }
        g_low_shadows = DEFAULT_LOW_SHADOWS;
        g_lod_scale = DEFAULT_LOD_SCALE;
        g_res_pct = DEFAULT_RES_PCT;
    }

    /* NativeFG cave capacity and complete padding/readback contract. */
    {
        uint8_t cave[FG_RT_CAVE_CAPACITY];
        uint8_t blob[4524u];
        size_t i;
        if (FG_RT_CAVE_RVA != 0x08f6a820u ||
            FG_RT_CAVE_END_RVA != 0x08f6c000u ||
            FG_RT_CAVE_CAPACITY != 6112u ||
            !fg_rt_blob_fits(sizeof(blob)) ||
            !fg_rt_blob_fits(4524u) ||
            fg_rt_blob_fits(0u) ||
            fg_rt_blob_fits((size_t)FG_RT_CAVE_CAPACITY + 1u)) {
            fprintf(stderr, "NativeFG cave size/bounds validation failed\\n");
            return 1;
        }
        for (i = 0; i < sizeof(cave); i++)
            cave[i] = (i & 1u) ? 0xccu : 0x00u;
        for (i = 0; i < sizeof(blob); i++)
            blob[i] = (uint8_t)(i * 37u + 11u);
        memcpy(cave, blob, sizeof(blob));
        if (fg_rt_cave_status(cave, blob, sizeof(blob)) != 1) {
            fprintf(stderr, "NativeFG installed-blob readback validation failed\\n");
            return 1;
        }
        cave[sizeof(blob) + 7u] = 0x90u;
        if (fg_rt_cave_status(cave, blob, sizeof(blob)) != -1) {
            fprintf(stderr, "NativeFG cave non-padding guard validation failed\\n");
            return 1;
        }
        memset(cave, 0, sizeof(cave));
        if (fg_rt_cave_status(cave, blob, sizeof(blob)) != 0) {
            fprintf(stderr, "NativeFG clean-cave preflight validation failed\\n");
            return 1;
        }
    }

    /* NativeFG must not be advertised from the request flag alone. */
    {
        char flags[256];
        g_fg_probe = 1u;
        g_fg_runtime_verified = 0;
        format_opt_flags(flags, sizeof(flags));
        if (strstr(flags, "NativeFG")) {
            fprintf(stderr, "NativeFG status appeared before verified installation\\n");
            return 1;
        }
        g_fg_runtime_verified = 1;
        format_opt_flags(flags, sizeof(flags));
        if (!strstr(flags, "NativeFG")) {
            fprintf(stderr, "NativeFG status missing after verified installation\\n");
            return 1;
        }
        g_fg_runtime_verified = 0;
        g_fg_probe = DEFAULT_FG_PROBE;
    }

    puts("Patch catalog OK: Weather, camera/startup, Water FFT, SSAO, SSSR, ParticleDensity, SoftShadow/LOD writers, and NativeFG cave/status guards.");
    return 0;
}
