# Recommended Settings (`fps.txt`)

Copy any preset below into `/data/gtavi-unlockfps/fps.txt` over FTP (any omitted options are automatically filled with their defaults, so `close_fix=1` and `weather_fix=1` stay enabled). If `daemon=1` is enabled, changes take effect automatically the next time you restart GTAVI (no need to reload the `.elf`).

> **Memory limit for high `res_pct`:** With default settings, going above **`67%`** on base PS5 Fat/Slim or **`66%`** on PS5 Pro will crash the game on startup due to its built-in memory limit (even with `output_res=1440` or `1080`). To go higher (e.g. `70`–`100`), enable **`pro_highres=1`** (PS5 Pro, 4K output — see preset 4) or **`base_highres=1`** *(experimental, base PS5)* and load the payload **before** starting the game.

---

## PS5 Fat / Slim

### 1. Balanced FPS & Sharpness on 4K TV *(Recommended)*
```ini
fps=60
res_pct=50
refresh_hz=60
site1_swapchain_cadence_120=0
output_res=0
pro_rt_half=0
daemon=1
```
* Renders internally at **`1920×1080`** and upscales to 4K via `TAA2U` (~44–50+ FPS, pairs well with PS5 VRR 48–60 Hz).
* For a slightly sharper image at the cost of a few FPS, try `res_pct=55` (`2112×1188`) or `60` (`2304×1296`).

### 2. Locked 40 FPS on 120 Hz Displays *(Balanced Sharpness & Smoothness)*
```ini
fps=40
res_pct=55
refresh_hz=120
output_res=0
pro_rt_half=0
daemon=1
```
* **Requires forcing 120 Hz output externally via [ps-patch-system](https://github.com/illusionyy/ps-patch-system)** (GTAVI does not switch HDMI to 120 Hz on its own; setting `refresh_hz=120` on a 60 Hz signal will cap FPS to 20).
* Locks hardware V-Sync to an even **`40.00 FPS`** (`120 / 3`) at **`2112×1188` → `TAA2U` 4K** (`res_pct=50` if you want extra headroom in dense city scenes).

### 3. Locked 30 FPS on 60 Hz TV *(Rock-Solid Frame Pacing & Cooler Temps)*
```ini
fps=30
res_pct=50
refresh_hz=60
output_res=0
pro_rt_half=0
daemon=1
```
* Hardware-locks to **`30.00 FPS`** (`60 / 2`) while cutting internal pixels by ~44% vs stock, eliminating 30 FPS dips and keeping the console cooler/quieter. Try `res_pct=55` or `60` if you want a sharper image.

### 4. 1440p Monitor (No 4K Double-Scaling) *(Experimental)*
```ini
fps=60
res_pct=0
refresh_hz=60
output_res=1440
pro_rt_half=0
daemon=1
```
* Outputs natively at **`2560×1440`** with stock `67%` internal scaling (`1706×960` → `1440p`), avoiding 4K upscaling/downscaling on 1440p monitors and saving GPU time on post-processing/HUD. Keep `res_pct` at `0` (or `<= 67`).

---

## PS5 Pro

### 1. Balanced FPS & PSSR Quality (4K 60 Hz / VRR) *(Recommended)*
```ini
fps=60
res_pct=55
refresh_hz=60
output_res=0
pro_rt_half=0
daemon=1
```
* Renders internally at **`2112×1188`** and upscales to 4K via native **PSSR**.
* Keep `res_pct` at **`66` or lower** (or `0` for stock `2560×1440`); going higher crashes on startup unless `pro_highres=1` is enabled (see preset 4).

### 2. Locked 40 FPS on 120 Hz Displays
```ini
fps=40
res_pct=60
refresh_hz=120
output_res=0
pro_rt_half=0
daemon=1
```
* **Requires forcing 120 Hz output externally via [ps-patch-system](https://github.com/illusionyy/ps-patch-system)** (GTAVI does not switch HDMI to 120 Hz on its own; setting `refresh_hz=120` on a 60 Hz signal will cap FPS to 20). Locks hardware V-Sync to an even **`40.00 FPS`** (`120 / 3`) at **`2304×1296` → PSSR 4K**.

### 3. Maximum FPS on PS5 Pro *(Experimental)*
```ini
fps=60
res_pct=50
refresh_hz=60
output_res=0
pro_rt_half=1
daemon=1
```
* **`1920×1080` → PSSR 4K** with RT Reflections lowered from full-res (Tier 3) to half-res (matching base PS5) for maximum FPS while keeping PSSR and intact ocean water.

### 4. Above-Stock Resolution with Full RT *(Experimental)*
```ini
fps=40
res_pct=80
refresh_hz=120
output_res=0
pro_rt_half=0
daemon=0
pro_highres=1
```
* **`3072x1728` -> PSSR 4K** with full-res RT. `fps=40` needs forced 120 Hz (see preset 2); otherwise use `fps=30`, `refresh_hz=60`.
* `pro_highres=1` enlarges the render heaps that cause the `67%+` crash (`0x08930da7`) and takes the memory from the main pool. Load the payload **before** starting GTAVI, or it falls back to `2532x1424`.
* Sizes are rounded to even width/height; odd sizes (e.g. `2572x1447` at 67%) give green speckles in RT reflections.
* Up to `res_pct=90` tested clean. 85%+ dips below 30 FPS; 100% boots but leaves almost no main pool headroom.

---

## Combining `output_res` with `res_pct`

`res_pct` always scales relative to **`output_res`**. With default settings, keep `res_pct` at **`0` or `<= 67`** on base PS5 and **`0` or `<= 66`** on PS5 Pro (higher values require `pro_highres=1` on PS5 Pro at 4K, or experimental `base_highres=1` on base PS5):

| `output_res` | `res_pct` | Effective Internal → Output | Notes |
| --- | --- | --- | --- |
| `0` *(4K)* | `50` | `1920×1080` → `3840×2160` | **Default** — best balance on 4K TVs. |
| `0` *(4K)* | `55` / `60` | `2112×1188` / `2304×1296` → `3840×2160` | Sharper 4K output (works on PS5 & PS5 Pro). |
| `1440` | `0` *(stock)* | `1706×960` (PS5) / `1493×840` (Pro) → `2560×1440` | Native 1440p output without 4K upscaling/post-FX. |
| `1440` | `60` | `1536×864` → `2560×1440` | Confirmed working on PS5 Pro (`67%+` crashes with default memory). |
| `1080` | `0` *(stock)* | `1280×720` → `1920×1080` | Native 1080p output (lightest GPU load). |

---

## Experimental GPU & Memory Tweaks *(v1.18)*

All options below default to **`0` (off)** and can be combined with any preset above (load the payload **before** starting GTAVI):

* **`pro_taa2u=1`** *(PS5 Pro)* — uses standard TAA upscaling instead of PSSR on PS5 Pro (can improve FPS or reduce shimmering on trees/foliage).
* **`low_shadows=1`** *(PS5 & PS5 Pro)* — lowers shadow resolution for extra FPS.
* **`low_volumetric=1`** *(PS5 & PS5 Pro)* — lowers fog / volumetric lighting resolution for extra FPS.
* **`base_highres=1`** *(Base PS5)* — expands base PS5 video memory at startup so you can test `res_pct` above `67` without crashing (e.g. `output_res=1440` with `res_pct=75–100`).


## Experimental SITE1 Swapchain Cadence Override

Add this line to `/data/gtavi-unlockfps/fps.txt` only for an isolated test:

```ini
site1_swapchain_cadence_120=1
```

Set it back to `0` to leave SITE1 to the normal FPS writer on the next fresh GTAVI process launch. The override writes `B8 78 00 00 00 90` at `SITE1_RVA=0x3f73e51` after the payload's 64-byte context check. It does not force 120 Hz HDMI output, does not replace the six-site `refresh_hz=120` patch, and does not by itself establish a complete or synchronized 120 FPS path. Test only as an experimental single-site variable.


## Weather Fix *(GTA VI PPSA38500, AppVer 01.002.001)*

The payload now includes ZiZc3's seven-site Weather fix. It restores rain, storms, fog and seasonal weather for the specific **PPSA38500 AppVer 01.002.001** build. It is enabled by default:

```ini
weather_fix=1
```

Set `weather_fix=0` to disable it. The runtime patcher checks the original bytes at all seven sites before making any change, then verifies every write by reading it back. It skips the group if a site does not match the supported original bytes or if memory is already in a mixed original/patched state. If all seven replacements are already present, it recognizes the fix as already applied.

This setting does not alter FPS, render resolution, or the swapchain cadence options. It is version-specific; do not assume it applies to other title IDs or game versions.

## Visual Effects Fixes *(GTA VI PPSA38500, AppVer 01.002.001)*

These three optional settings reproduce ZiZc3's visual patch groups. They default to `0` (off), can be enabled independently, and are appended automatically to an existing `fps.txt` if the keys are missing:

```ini
no_vignette=1
no_depth_of_field=1
no_lens_flare=1
```

- `no_vignette=1` removes the vignette at the two upstream-identified sites used for driving/aiming.
- `no_depth_of_field=1` disables depth of field through the upstream one-byte setting change.
- `no_lens_flare=1` applies all three upstream lens-flare sites. The upstream `patches.h` comment says the selected timecycle slot is shared by `PhotoMode_LensFlaresMin` and `PhotoMode_BloomMin`; treat the exact visual scope as something to check in-game, rather than assuming bloom is unaffected.

The runtime patcher checks every site's exact original bytes before writing, accepts an already-patched group, refuses unknown or mixed group states, and verifies every write by readback. These options are restricted to title ID `PPSA38500` and the original signatures published for AppVer `01.002.001`; a byte mismatch skips that entire option. They do not guarantee a frame-rate gain.
