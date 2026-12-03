/* Native PS5 Oberon (gfx1013) Compute Shader: Forward MCFG (N+0.5) + Disocclusion & HUD Guard.
 * Warps ONLY the latest real frame (curr) forward by +0.5*MV so there is zero double-image
 * ghosting and strictly monotonic forward motion (N -> N+0.5 -> N+1).
 * Resolution-independent (supports 3840x2160, 2560x1440, 1920x1080 swapchains).
 *
 * Dispatch: Wave64, 8x8 threads/group, (out_w/8)x(out_h/8) groups.
 *   s[0:1] = desc_table_va:
 *     +0x00: T# curr (out_w x out_h R10G10B10A2_UNORM)
 *     +0x20: T# prev (out_w x out_h R10G10B10A2_UNORM)
 *     +0x40: T# out  (out_w x out_h R10G10B10A2_UNORM, buf[2])
 *     +0x60: T# vel  (vel_w x vel_h RG16F)
 *     +0x80: u32 vel_w, vel_h, vel_ok, max_x (out_w - 1)
 *     +0x90: u32 max_y (out_h - 1), hud_top_y, hud_mm_x, hud_mm_y
 *     +0xa0: f32 inv_out_w, inv_out_h, half_out_w, half_out_h
 *     +0xb0: u32 hud_br_x, hud_br_y, ret_x0, ret_y0
 *   s2     = workgroup_id_x
 *   s3     = workgroup_id_y
 *   v0     = local_id_x (0..7)
 *   v1     = local_id_y (0..7)
 */
.text
.globl fg_blend_main
.p2align 8
fg_blend_main:
    s_load_dwordx8 s[4:11],  s[0:1], 0x00
    s_load_dwordx8 s[12:19], s[0:1], 0x20
    s_load_dwordx8 s[20:27], s[0:1], 0x40
    s_load_dwordx8 s[28:35], s[0:1], 0x60
    s_load_dwordx4 s[36:39], s[0:1], 0x80
    s_load_dwordx4 s[52:55], s[0:1], 0x90
    s_load_dwordx4 s[56:59], s[0:1], 0xa0
    s_load_dwordx4 s[60:63], s[0:1], 0xb0
    s_waitcnt lgkmcnt(0)

    /* Output pixel coordinates: v2 = px (0..max_x), v3 = py (0..max_y) */
    s_lshl_b32 s2, s2, 3
    s_lshl_b32 s3, s3, 3
    v_add_nc_u32 v2, s2, v0
    v_add_nc_u32 v3, s3, v1
    v_cvt_f32_u32 v4, v2
    v_cvt_f32_u32 v5, v3

    /* Sample unwarped curr(p) and prev(p) for static HUD/UI & Guard D */
    image_load v[16:19], v[2:3], s[4:11]  dmask:0xf dim:SQ_RSRC_IMG_2D
    image_load v[20:23], v[2:3], s[12:19] dmask:0xf dim:SQ_RSRC_IMG_2D
    s_waitcnt vmcnt(0)

    /* If Velocity T# not yet captured, output clean curr(p) */
    s_cmp_eq_u32 s38, 0
    s_cbranch_scc1 .Lstore

    /* Static pixel / HUD check: diff_p = |curr.r-prev.r| + |curr.g-prev.g| + |curr.b-prev.b| */
    s_mov_b32 s44, 0x7fffffff
    v_sub_f32 v24, v20, v16
    v_sub_f32 v25, v21, v17
    v_sub_f32 v26, v22, v18
    v_and_b32 v27, s44, v24
    v_and_b32 v28, s44, v25
    v_and_b32 v29, s44, v26
    v_add_f32 v27, v27, v28
    v_add_f32 v27, v27, v29
    v_mov_b32 v30, v27                  /* save diff_p = |curr(p) - prev(p)| for Guard D */

    /* Map output (px, py) -> Velocity (vx, vy) = (px * vel_w / out_w, py * vel_h / out_h) */
    v_cvt_f32_u32 v6, s36
    v_cvt_f32_u32 v7, s37
    v_mul_f32 v24, s56, v6              /* vel_w / out_w (reused for q) */
    v_mul_f32 v25, s57, v7              /* vel_h / out_h (reused for q) */
    v_mul_f32 v10, v4, v24
    v_mul_f32 v11, v5, v25
    v_cvt_u32_f32 v10, v10
    v_cvt_u32_f32 v11, v11

    image_load v[8:9], v[10:11], s[28:35] dmask:0x3 dim:SQ_RSRC_IMG_2D
    s_waitcnt vmcnt(0)

    /* Convert internal-res pixel MV (RG16F) to half-frame output pixel offset:
     * dx = mvx * (half_out_w / vel_w), dy = mvy * (half_out_h / vel_h) */
    v_rcp_f32 v6, v6
    v_rcp_f32 v7, v7
    v_mul_f32 v6, s58, v6
    v_mul_f32 v7, s59, v7
    v_mul_f32 v8, v8, v6
    v_mul_f32 v9, v9, v7

    /* Reject RAGE -10000 sentinels & NaN (> 400 px); real 4K camera pan reaches ~250 px half-frame */
    v_and_b32 v10, s44, v8
    v_and_b32 v11, s44, v9
    v_max_f32 v10, v10, v11
    s_mov_b32 s40, 0x43c80000           /* 400.0 px max valid pan displacement */
    v_mov_b32 v14, 0
    v_cmp_nge_f32 vcc, s40, v10         /* true if max(|dx|,|dy|) > 400.0 or NaN */
    v_cndmask_b32 v8, v8, v14, vcc
    v_cndmask_b32 v9, v9, v14, vcc

    /* Lock static HUD/UI (diff_p < 0.025) + HUD zones (top bar, minimap, bottom-right, center reticle) */
    s_mov_b32 s45, 0x3ccccccd           /* 0.025 */
    v_cmp_gt_f32 vcc, s45, v27
    v_cmp_gt_u32_e64 s[46:47], s53, v3  /* py < hud_top_y */
    s_or_b64 vcc, vcc, s[46:47]
    v_cmp_gt_u32_e64 s[46:47], s54, v2  /* px < hud_mm_x */
    v_cmp_lt_u32_e64 s[48:49], s55, v3  /* py > hud_mm_y */
    s_and_b64 s[46:47], s[46:47], s[48:49]
    s_or_b64 vcc, vcc, s[46:47]
    v_cmp_lt_u32_e64 s[46:47], s60, v2  /* px > hud_br_x */
    v_cmp_lt_u32_e64 s[48:49], s61, v3  /* py > hud_br_y */
    s_and_b64 s[46:47], s[46:47], s[48:49]
    s_or_b64 vcc, vcc, s[46:47]
    s_mov_b32 s40, 48
    v_sub_nc_u32 v26, v2, s62
    v_sub_nc_u32 v27, v3, s63
    v_cmp_gt_u32_e64 s[46:47], s40, v26
    v_cmp_gt_u32_e64 s[48:49], s40, v27
    s_and_b64 s[46:47], s[46:47], s[48:49]
    s_or_b64 vcc, vcc, s[46:47]
    v_cndmask_b32 v8, v8, v14, vcc
    v_cndmask_b32 v9, v9, v14, vcc

    /* Forward-extrapolated coord q = clamp(round(p + d), 0, [max_x, max_y]) */
    v_add_f32 v10, v4, v8
    v_add_f32 v11, v5, v9
    v_rndne_f32 v10, v10
    v_rndne_f32 v11, v11
    v_cvt_i32_f32 v10, v10
    v_cvt_i32_f32 v11, v11
    v_max_i32 v10, 0, v10
    v_min_i32 v10, s39, v10
    v_max_i32 v11, 0, v11
    v_min_i32 v11, s52, v11

    /* Map q -> Velocity texel coord (v12, v13) and fetch vel(q), curr(q), prev(q) */
    v_cvt_f32_u32 v12, v10
    v_cvt_f32_u32 v13, v11
    v_mul_f32 v12, v12, v24
    v_mul_f32 v13, v13, v25
    v_cvt_u32_f32 v12, v12
    v_cvt_u32_f32 v13, v13

    image_load v[28:29], v[12:13], s[28:35] dmask:0x3 dim:SQ_RSRC_IMG_2D
    image_load v[20:23], v[10:11], s[4:11]  dmask:0xf dim:SQ_RSRC_IMG_2D
    image_load v[12:15], v[10:11], s[12:19] dmask:0xf dim:SQ_RSRC_IMG_2D
    s_waitcnt vmcnt(0)

    /* Guard A: Velocity consistency |d_q - d_p| <= max(2.0, 0.12 * |d_p|); -10000 sentinels at q rejected */
    v_mul_f32 v28, v28, v6
    v_mul_f32 v29, v29, v7
    v_sub_f32 v28, v28, v8
    v_sub_f32 v29, v29, v9
    v_and_b32 v28, s44, v28
    v_and_b32 v29, s44, v29
    v_add_f32 v28, v28, v29

    /* Guard B: Destination static HUD check |curr(q) - prev(q)| >= 0.025 (blocks HUD smear into sky) */
    v_sub_f32 v24, v20, v12
    v_sub_f32 v25, v21, v13
    v_sub_f32 v26, v22, v14
    v_and_b32 v24, s44, v24
    v_and_b32 v25, s44, v25
    v_and_b32 v26, s44, v26
    v_add_f32 v27, v24, v25
    v_add_f32 v27, v27, v26

    v_and_b32 v24, s44, v8
    v_and_b32 v25, s44, v9
    v_add_f32 v24, v24, v25
    s_mov_b32 s40, 0x3df5c28f           /* 0.12 (smooth car pans, still blocks disocclusion) */
    v_mul_f32 v24, s40, v24
    s_mov_b32 s40, 0x40000000           /* 2.0 px floor */
    v_max_f32 v24, s40, v24
    v_cmp_ge_f32_e64 s[46:47], v24, v28 /* max(2.0, 0.12*|d_p|) >= |d_q - d_p| */
    v_cmp_le_f32 vcc, s45, v27          /* 0.025 <= diff_q */
    s_and_b64 vcc, vcc, s[46:47]

    /* Guard D (PR #45 photometric guard + luminance-adaptive night floor):
     *   luma_p = curr(p).r + curr(p).g + curr(p).b  (range 0.0..3.0)
     *   floor  = min(0.12, 0.03 + 0.12 * luma_p)
     *   Accept warp iff |curr(q) - curr(p)| <= floor + 1.00 * |curr(p) - prev(p)| */
    v_sub_f32 v24, v20, v16
    v_sub_f32 v25, v21, v17
    v_sub_f32 v26, v22, v18
    v_and_b32 v24, s44, v24
    v_and_b32 v25, s44, v25
    v_and_b32 v26, s44, v26
    v_add_f32 v24, v24, v25
    v_add_f32 v24, v24, v26             /* v24 = |curr(q) - curr(p)| */

    v_add_f32 v26, v16, v17
    v_add_f32 v26, v26, v18             /* v26 = luma_p = curr.r + curr.g + curr.b */
    s_mov_b32 s40, 0x3df5c28f           /* 0.12 */
    v_mul_f32 v26, s40, v26
    s_mov_b32 s40, 0x3cf5c28f           /* 0.03 (night floor) */
    v_add_f32 v26, s40, v26
    s_mov_b32 s40, 0x3df5c28f           /* 0.12 (daylight cap) */
    v_min_f32 v26, s40, v26

    v_add_f32 v25, v26, v30             /* v25 = adaptive_floor + 1.00 * diff_p */
    v_cmp_ge_f32_e64 s[46:47], v25, v24 /* adaptive_floor + diff_p >= |curr(q) - curr(p)| */
    s_and_b64 vcc, vcc, s[46:47]

    /* Guard C: Reject q falling inside HUD zones (top bar, minimap, bottom-right, center reticle) */
    v_cmp_gt_u32_e64 s[46:47], s53, v11 /* qy < hud_top_y */
    v_cmp_gt_u32_e64 s[48:49], s54, v10 /* qx < hud_mm_x */
    v_cmp_lt_u32_e64 s[50:51], s55, v11 /* qy > hud_mm_y */
    s_and_b64 s[48:49], s[48:49], s[50:51]
    s_or_b64 s[46:47], s[46:47], s[48:49]
    v_cmp_lt_u32_e64 s[48:49], s60, v10 /* qx > hud_br_x */
    v_cmp_lt_u32_e64 s[50:51], s61, v11 /* qy > hud_br_y */
    s_and_b64 s[48:49], s[48:49], s[50:51]
    s_or_b64 s[46:47], s[46:47], s[48:49]
    s_mov_b32 s40, 48
    v_sub_nc_u32 v26, v10, s62
    v_sub_nc_u32 v27, v11, s63
    v_cmp_gt_u32_e64 s[48:49], s40, v26
    v_cmp_gt_u32_e64 s[50:51], s40, v27
    s_and_b64 s[48:49], s[48:49], s[50:51]
    s_or_b64 s[46:47], s[46:47], s[48:49]
    s_andn2_b64 vcc, vcc, s[46:47]
    v_cndmask_b32 v16, v16, v20, vcc
    v_cndmask_b32 v17, v17, v21, vcc
    v_cndmask_b32 v18, v18, v22, vcc
    v_cndmask_b32 v19, v19, v23, vcc

.Lstore:
    image_store v[16:19], v[2:3], s[20:27] dmask:0xf dim:SQ_RSRC_IMG_2D
    s_endpgm
