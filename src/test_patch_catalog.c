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

int main(void) {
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

    puts("Patch catalog OK: Weather v3.3, first-person, skip-intro, Water FFT, and setter-level SSAO cap.");
    return 0;
}
