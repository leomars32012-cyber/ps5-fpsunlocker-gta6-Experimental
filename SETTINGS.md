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
* **`1920×1080` → PSSR 4K** with the PS5 Pro GlobalIlluminationQuality tier forced to Tier 0 across all four reader sites, reducing RT/GI workload while keeping PSSR and intact ocean water.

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
* Render dimensions are aligned to multiples of four to avoid reflection-buffer edge artefacts at certain `res_pct` values.
* Up to `res_pct=90` tested clean. 85%+ dips below 30 FPS; 100% boots but leaves almost no main pool headroom.

---

## 120 Hz, 40 FPS & VRR Note

- **Locked 40 FPS (`fps=40`, `refresh_hz=120`) does not require VRR:** On a forced 120 Hz signal, GTAVI uses a hardware `120 / 3` divider (`25.0 ms` per frame). As long as the selected settings sustain 40 FPS, frame pacing remains evenly divided even without VRR.
- **PS5 VRR range is approximately `48–120 Hz`:** GTAVI does not provide native low-frame-rate compensation below 48 FPS. For VRR to smooth fluctuations continuously, use `fps=60` with settings that keep gameplay above 48 FPS (for example `res_pct=50` plus optional `low_shadows`, `low_volumetric`, `lod_scale`, or `pro_rt_half=1` on PS5 Pro).

---

## Independent FPS Cap and fwTimer Behavior

`fps` controls the game's FPS cap. Set `fps=0` to retain the game's native FPS cap:

```ini
fps=0
```

The fwTimer patch is independent of this setting. The payload still applies its established `1/3000 s` timestep floor and updates the live timer globals when the guarded code sites match. There is no `fwtimer_floor_mode` configuration option in the current build; do not add one. Setting `fps=0` does not disable the fwTimer patches or live timer-global writes.

## Native Frame Generation (Experimental)

NativeFG is an opt-in experimental PS5 GPU frame-generation path. It is disabled by default:

```ini
fg_probe=0
```

For a deliberate NativeFG test, set:

```ini
fps=30
fg_probe=1
```

The implementation also targets a 40 FPS base mode for 40→80 generation. These are intended operating targets, not guaranteed output rates or a promise of stable 60/80 FPS in every scene. Keep the existing FPS and resolution settings appropriate for the base frame rate; do not treat frame generation as a replacement for the game's own rendering workload.

NativeFG uses game motion-vector data, a custom PS5 Oberon GPU compute shader, a third VideoOut buffer, GPU completion fencing, and paced presentation with queue-aware recovery. The current path supports 4K (3840×2160), 1440p (2560×1440), and 1080p (1920×1080) output paths. It allocates a 32 MB direct-memory output buffer and reserves 64 MB of main-pool headroom.

**Important safeguards and limitations:**
- NativeFG is experimental and disabled unless `fg_probe=1` is explicitly configured.
- The required runtime, VideoOut, and TAA2U/PSSR upscaler hooks must verify before NativeFG is reported as active. A failed upscaler-hook verification disables NativeFG for that session.
- If a partial hook installation cannot be restored to a verified safe state, the payload deliberately leaves GTAVI stopped. Close the game from the PS5 menu; do not attempt to continue that session.
- The additional buffer and main-pool reservation consume resources. Avoid combining NativeFG with aggressive heap-expansion/high-resolution settings unless you are intentionally testing that combination.
- The 30→60 and 40→80 figures describe target frame-generation modes, not measured or guaranteed performance. Validate stability and frame pacing in your own gameplay.

To return to the normal non-generated path, set `fg_probe=0` and restart GTAVI.

## Approximate FPS Benchmarks

These are approximate community-reported ranges, not guaranteed results. FPS varies significantly by location, scene complexity, game version, and console cooling:

| Console | Settings Summary | Typical FPS | Notes |
| --- | --- | --- | --- |
| **PS5 Fat / Slim** | `fps=30`, `res_pct=50`, `output_res=0` | **Locked 30** | Lower internal resolution can reduce stock 30 FPS dips. |
| **PS5 Fat / Slim** | `fps=40`, `res_pct=50`–`55`, `refresh_hz=120` | **Locked 40** | Requires forced 120 Hz; `low_shadows=2` or `low_volumetric=1` may help in dense city scenes. |
| **PS5 Fat / Slim** | `fps=60`, `res_pct=50`, `output_res=0` | **~44–55+** | Add `low_shadows=2/3`, `low_volumetric=1`, or `lod_scale=80` to improve lows. |
| **PS5 Fat / Slim** | `fps=60`, `res_pct=80`, `output_res=1440`, `base_highres=1` | **~26** | GPU-bound; `res_pct=75` is the more practical high-resolution target. |
| **PS5 Pro** | `fps=60`, `res_pct=55`, `output_res=0` | **~50–60** | Recommended PSSR 4K balance. |
| **PS5 Pro** | `fps=60`, `res_pct=50`, `pro_rt_half=1` | **~55–60** | Reported smoother 60 FPS behavior; verify your own scenes. |
| **PS5 Pro** | `fps=40`, `res_pct=60`–`80`, `refresh_hz=120`, `pro_highres=1` | **Locked 40** | High-resolution mode; settings above 80% may reduce headroom. |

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

All options below default to **stock behavior** and can be combined with the presets above. Load the payload **before** starting GTAVI so boot-time patches and memory changes are applied before the game allocates its render resources.

| Option | Values | Default | Effect |
| --- | --- | --- | --- |
| `motion_blur` | `0` / `1` | `1` | `1` leaves motion blur at the game default; `0` disables it at both guarded read sites. |
| `low_shadows` | `0`–`3` | `0` | `1` selects the 1280 shadow-map tier; `2` additionally forces the faster soft-shadow filter; `3` also disables dynamic and LOD ray-traced shadows. Level 3 retains ocean water and global illumination. |
| `low_reflections` | `0` / `1` | `0` | Reduces the environment reflection-map resolution from 256 to 128. |
| `low_water` | `0` / `1` | `0` | *(PPSA38500 01.002.001 only)* Replaces the five-byte Water Wave FFT shift instruction with `xor ecx,ecx` + NOPs; the following store writes zero to the water FFT quality global. Exact-byte guarded. |
| `low_ssao` | `0` / `1` | `0` | *(PPSA38500 01.002.001 only)* Exact-byte guarded patch changes the complete `SetSSAOQuality` numerator instruction from `15` to `7`. The setter then computes a maximum of 7 samples on every call, so later graphics-setting reapplications retain the cap; no polling. |
| `low_sssr` | `0` / `1` | `0` | *(PPSA38500 01.002.001 only)* Changes the per-frame SSSR tier selection to Tier 1 instead of Tier 2 using the verified five-byte branch patch. |
| `particle_density_pct` | `0`, or `25`–`100` | `0` | *(PPSA38500 01.002.001 only)* Sets ParticleDensity to the selected percentage (`0` = stock; `25` = `0.25f`; `100` = `1.0f`). A 16-byte `ApplySettings` patch preserves the value on later settings reapplications, with one verified live-global write at launch and no polling. |
| `low_volumetric` | `0` / `1` | `0` | Lowers both volumetric raymarch and volumetric lighting quality to tier 0. This is separate from `low_reflections`. |
| `lod_scale` | `0`, or `50`–`100` | `0` | Sets draw distance to the requested percentage (`0` = stock). Lower values can reduce CPU and GPU load in dense scenes; values below 50 are rejected. |
| `low_bvh` | `0` / `1` | `0` | Lowers ray-tracing BVH geometry-tree quality to reduce CPU and GPU RT overhead. |
| `pro_rt_half` | `0` / `1` | `0` | *(PS5 Pro)* Applies the RT/GI quality-tier override at all four GlobalIlluminationQuality reader sites. |
| `base_highres` | `0` / `1` | `0` | *(Base PS5)* Dynamically expands the transient render heap and heap #2 based on `res_pct`: the smaller expansion is used at or below 75%; the larger expansion is used above 75%. The added memory is taken from the shared main pool. |
| `pro_highres` | `0` / `1` | `0` | *(PS5 Pro)* Expands the render heap for higher internal resolutions; requires early payload loading and 4K output. |

**Candidate mapping:** The fwTimer delta-time floor is already part of the core FPS-unlock path; no duplicate setting was added. The soft-shadow filter uses `low_shadows=2`, environment reflection maps use `low_reflections=1`, and point/spot RT shadow reductions use `low_shadows=3`. The additional candidates are `low_water=1`, `low_ssao=1` (setter-level SSAO sample cap), `low_sssr=1` (Tier 1 SSSR), and `particle_density_pct=25..100` (ParticleDensity scale). The latter two are guarded for PPSA38500 AppVer 01.002.001; ParticleDensity uses a one-shot live-global write plus its ApplySettings patch, not a periodic lock.

**Memory caution:** These are experimental low-level changes. The heap options reduce the shared main pool to make room for render resources. Do not assume a higher resolution is stable solely because the payload reports that a heap patch was applied; validate game startup and sustained gameplay on the target console. No test in this guide requires running diagnostic commands on the console.

---

## Experimental SITE1 Swapchain Cadence Override

Add this line to `/data/gtavi-unlockfps/fps.txt` only for an isolated test:

```ini
site1_swapchain_cadence_120=1
```

Set it back to `0` to leave SITE1 to the normal FPS writer on the next fresh GTAVI process launch. The override writes `B8 78 00 00 00 90` at `SITE1_RVA=0x3f73e51` after the payload's 64-byte context check. It does not force 120 Hz HDMI output, does not replace the six-site `refresh_hz=120` patch, and does not by itself establish a complete or synchronized 120 FPS path. Test only as an experimental single-site variable.


## Weather Fix *(GTA VI PPSA38500, AppVer 01.002.001)*

The payload now includes ZiZc3's story-aware Weather fix v3.3 for the specific **PPSA38500 AppVer 01.002.001** build. It restores the chapter-aware seasonal behavior using Rockstar's own season cycles, rather than leaving the game stuck on sunny weather. It is enabled by default:

```ini
weather_fix=1
```

Set `weather_fix=0` to disable it. The runtime patcher preflights both sites before writing: a 506-byte code routine at RVA `0x08f6a400` and its seven-byte hook at RVA `0x0151bf25`. It accepts only the all-original or all-patched state, verifies every write by reading it back, and rolls back touched sites if a later write/readback fails. The older seven-site Classic fix is no longer used by this setting; the two implementations must not be combined.

This setting does not alter FPS, render resolution, or the swapchain cadence options. It is version-specific; do not assume it applies to other title IDs or game versions.

## Startup and First-Person Camera Options *(GTA VI PPSA38500, AppVer 01.002.001)*

The following optional patches are disabled by default and are appended automatically to an existing `fps.txt` if their keys are missing:

```ini
skip_intro=1
first_person=1
```

- `skip_intro=1` skips the Rockstar logo movie at startup.
- `first_person=1` enables the on-foot camera toggle: press **R3 + D-pad Right** to switch between first- and third-person. It does not force first-person permanently.

Each feature is a two-site patch group. The payload verifies the complete original-byte state before writing, checks every write by readback, and rolls back touched sites if a later write/readback fails. Both are restricted to `PPSA38500` AppVer `01.002.001`.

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
