# Upstream v1.20 Integration Audit — Experimental fork

**Date:** 2026-11-30  
**Baseline:** `main` at `a3670b9ea65e2d1a97b9d01ceadc08193c3ab03e`  
**Upstream:** `HSgod/ps5-fpsunlocker-gta6`, release `v1.20`

## Implemented selectively

- Live MotionBlur global is written before `update_live_globals()` can return because the target frame-time is already correct. This fixes the upstream-reported `motion_blur=0` live-update gap.
- Process detection distinguishes 1 ms heap-critical polling from 50 ms early graphics polling and the normal 100 ms interval.
- The Experimental fork's guarded weather restoration, visual-effect options, SITE1 cadence override, and expanded high-resolution heap reservation are preserved.

## Deliberately not transplanted

Upstream v1.20 adds automatic HDMI 120 Hz negotiation via a `sceVideoOutOpen` GOT hook, a fixed executable code cave, a RELRO symbol table, and a status word at RVA `0xdc86600`.

The Experimental fork reserves the heap-page array through RVA `0xdc87000`. Therefore, the upstream status word falls inside the fork's reserved heap-array range. The cave also embeds RIP-relative references to that status RVA. Moving the status word without verifying the target executable's mapped segment boundaries and updating/revalidating every displacement would be speculative.

The hook is **not enabled**. Existing `refresh_hz=60|120` behavior is preserved; `refresh_hz=120` still assumes 120 Hz output has already been forced externally. No automatic HDMI configuration claim is made.

## Static LSFG / AGC research boundary

The Stage 2A–2E research reports establish GTA's native AGC/VideoOut direction, corrected import ownership, and unresolved resource-object / final scanout path details. They do **not** prove a safe additional LSFG dispatch or presentation path. No LSFG runtime code is introduced by this update.

## Validation status

Host resolution tests are extended to cover the new polling decision. Full platform payload build and CI must run on the branch. No PS5 runtime test is claimed.
