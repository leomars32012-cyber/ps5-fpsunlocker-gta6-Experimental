/* Host self-check for compute_resolution(): cc -DHOST_TEST test_resolution.c && ./a.out */
#define main unlock_main
#include "gtavi-unlockfps.c"
#undef main
#include <assert.h>

static void run(uint32_t pct, uint32_t highres, uint32_t out) {
    g_res_pct = pct; g_pro_highres = highres; g_output_res = out;
    compute_resolution();
    printf("res_pct=%u highres=%u out=%u -> %ux%u scale %.6f heap %u pages\n",
           pct, highres, out, g_res_w, g_res_h, (double)g_scale, g_heap_pages);
}

int main(void) {
    uint32_t pct;
    run(67, 1, 0);  /* mod-4 aligned: exact 2560x1440 */
    assert(g_res_w == 2560 && g_res_h == 1440 && g_heap_pages > HEAP_PAGES_STOCK && g_heap_pages <= 0x3900);
    run(70, 1, 0);  /* measured clean with 0x4000 pages: 2688x1512, no array move */
    assert(g_res_w == 2688 && g_res_h == 1512 && g_heap_pages <= HEAP_PAGES_ARRAY);
    run(80, 1, 0);  /* measured clean: 3072x1728 with 0x5c00 pages (array moved) */
    assert(g_res_w == 3072 && g_res_h == 1728 && g_heap_pages > HEAP_PAGES_ARRAY && g_heap_pages <= 0x5c00);
    run(90, 1, 0);  /* measured clean: 3456x1944 with 0x7880 pages */
    assert(g_res_w == 3456 && g_res_h == 1944 && g_heap_pages <= 0x7900);
    run(100, 1, 0); /* measured clean: native 3840x2160 with 0x9a40 pages */
    assert(g_res_w == 3840 && g_res_h == 2160 && g_heap_pages <= 0x9a40 && g_heap_pages <= HEAP_PAGES_MAX);
    run(60, 1, 0);  /* below stock: no heap change */
    assert(g_res_w == 2304 && g_res_h == 1296 && g_heap_pages == 0);
    run(67, 0, 0);  /* without pro_highres: mod-4 size, no heap */
    assert(g_res_w == 2560 && g_res_h == 1440 && g_heap_pages == 0);
    run(50, 0, 1440);
    assert(g_res_w == 1280 && g_res_h == 720);
    run(67, 0, 1440); /* Issue #25: 1728x972 (even half-res 864x486, no RGB edge speckles) */
    assert(g_res_w == 1728 && g_res_h == 972);
    run(67, 0, 1080);
    assert(g_res_w == 1280 && g_res_h == 720);
    run(0, 1, 0);
    assert(g_scale == 0.0f && g_heap_pages == 0);

    /* Exhaustive check: every res_pct 25..100 on 4K/1440p/1080p must be divisible by 4. */
    for (pct = MIN_RES_PCT; pct <= MAX_RES_PCT; pct++) {
        uint32_t outs[3] = { 0, 1440, 1080 };
        int i;
        for (i = 0; i < 3; i++) {
            g_res_pct = pct; g_pro_highres = 0; g_output_res = outs[i];
            compute_resolution();
            assert((g_res_w & 3u) == 0 && (g_res_h & 3u) == 0);
        }
    }
    /* Base PS5 high-resolution heap and NativeFG share the main-pool budget.
     * At res_pct=72: +168 MB transient +256 MB heap #2 +32 MB fg_rt
     * leaves 5,780 MB in the main pool (5,812 MB without NativeFG). */
    {
        uint64_t heap_extra;
        uint64_t combined_pool;
        g_res_pct = 72u;
        g_base_highres = 1u;
        g_fg_probe = 1u;
        heap_extra = (uint64_t)(BASE_HEAP_PAGES_MED - BASE_HEAP_PAGES_STOCK) * 0x10000u
                   + BASE_HEAP2_ADD_MED;
        combined_pool = main_pool_after_reservations(heap_extra, g_fg_probe != 0u);
        assert(combined_pool == (uint64_t)5780u * 1024u * 1024u);
        assert(main_pool_after_reservations(heap_extra, 0) ==
               (uint64_t)5812u * 1024u * 1024u);
        assert(main_pool_after_reservations(0u, 1) ==
               (uint64_t)6204u * 1024u * 1024u);
        assert(main_pool_after_reservations(heap_extra, 1) + FG_RT_POOL_RESERVE ==
               main_pool_after_reservations(heap_extra, 0));
        g_base_highres = DEFAULT_BASE_HIGHRES;
        g_fg_probe = DEFAULT_FG_PROBE;
        g_res_pct = DEFAULT_RES_PCT;
    }

    /* v1.20 polling policy: 1 ms polling is reserved for heap changes. */
    {
        g_heap_pages = 0;
        g_base_highres = 0;
        assert(need_fast_poll() == 0);
        g_heap_pages = 1;
        assert(need_fast_poll() == 1);
        g_heap_pages = 0;
        g_base_highres = 1;
        assert(need_fast_poll() == 1);
        g_base_highres = 0;
    }

    puts("all resolution checks passed");
    return 0;
}
