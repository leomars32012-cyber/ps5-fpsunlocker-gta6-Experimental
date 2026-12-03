# GTA VI FPS Unlocker (PS5)

A lightweight `.elf` runtime payload for jailbroken **PlayStation 5** and **PS5 Pro** consoles. It provides an FPS-cap patch, a fixed `fwTimer` timestep, customizable `TAA2U` / **PSSR** render scaling, optional guarded graphics patches, and an experimental **Native Frame Generation** path—all applied in memory without modifying game files on disk.

## Requirements

* Jailbroken PlayStation 5 or PS5 Pro
* **Grand Theft Auto VI (`PPSA01547`, `PPSA29660`, `PPSA38500` — `v01.002.001`)**

## Download

* **Direct download:** Grab the latest prebuilt `.elf` from [**Releases**](https://github.com/leomars32012-cyber/ps5-fpsunlocker-gta6-Experimental/releases/latest).
* **PS5 Payload Manager (auto-updates):**
  1. Open **PS5 Payload Manager** → **Settings** → enable **Multiple Payload Sources**.
  2. Go to **Manage Sources** → **+ Add Source**.
  3. Paste:
     ```
     https://raw.githubusercontent.com/leomars32012-cyber/ps5-fpsunlocker-gta6-Experimental/main/repo.json
     ```

## Usage

1. Load `GTAVI UnlockFPS_v1.22-exp5.elf` through your Payload Manager (PLDMGR / `elfldr`).
2. A PS5 notification will appear confirming the payload is ready and waiting for GTAVI (`PPSA01547` / `PPSA29660` / `PPSA38500`) to launch *(up to 10 minutes in one-shot mode, or indefinitely when `daemon=1`)*.
3. Start GTAVI *(load the payload **before** starting the game so `TAA2U` / `PSSR` scaling and optional buffer/RT settings apply before render targets are allocated)*.
4. Once detected, the payload verifies the target code in memory, applies the selected patches, confirms readback, and either exits automatically (`daemon=0`) or stays running in the background to re-patch future launches (`daemon=1`).

## Native Frame Generation (experimental)

The repository includes an optional **native PS5 GPU frame-generation** implementation. It is separate from external LSFG applications and is disabled by default.

- **Enable:** set `fg_probe=1` in `/data/gtavi-unlockfps/fps.txt`. The default is `fg_probe=0`.
- **Intended modes:** nominal **30 → 60 FPS** and **40 → 80 FPS**, selected from the game's VideoOut flip-rate mode. Actual output depends on the game's frame delivery, display mode, and GPU workload; these are targets, not guarantees.
- **How it works:** hooks the game's `TAA2U` / `PSSR` execution and VideoOut buffer/flip path, reads the game's motion-vector data, and dispatches a custom PS5 Oberon (`gfx1013`) compute shader. The shader forward-warps the latest real frame by half a motion-vector step to create an intermediate presentation, with guards for static/UI regions and likely disocclusions.
- **Presentation and recovery:** uses a third VideoOut buffer, GPU completion fencing, paced presentation, and queue-aware recovery checks to avoid submitting generated frames when the real-frame queue is too far behind.
- **Output sizes:** the shader has paths for 4K (`3840×2160`), 1440p (`2560×1440`), and 1080p (`1920×1080`) output.
- **Memory and timing:** enabling NativeFG adds a dedicated direct-memory allocation and a main-pool reservation. Load the payload before launching the game so the reservation and hooks can be installed before the relevant allocations and rendering work.
- **Guards:** installation checks expected game/import state, requires a clean executable cave, and verifies writes and hooks by readback. Both TAA2U and PSSR upscaler hook checks must pass before the payload marks NativeFG fully verified; a mismatch is logged. If the installer cannot verify recovery from a partial hook installation, the payload deliberately leaves GTAVI stopped rather than allowing execution through an unsafe hook state.

NativeFG is experimental and build-specific. Keep `fg_probe=0` unless you are intentionally testing it, and do not assume compatibility with a different GTA VI executable update. The payload does not modify the game's files on disk.

## Configuration

The v1.22-exp5 payload includes the following configurable controls. **Included does not mean enabled:** each setting is read from `/data/gtavi-unlockfps/fps.txt`; the defaults below preserve stock behavior for optional graphics tweaks.

### Option groups at a glance

| Group | Options | Purpose |
| --- | --- | --- |
| **FPS & resolution** | `fps`, `res_pct`, `refresh_hz`, `output_res` | FPS target, internal render scale, 60/120 Hz timing, and optional 1440p/1080p output. |
| **Native frame generation** | `fg_probe` | Experimental motion-vector-based PS5 GPU frame generation; disabled by default. |
| **PS5 Pro** | `pro_highres`, `pro_rt_half`, `pro_taa2u` | Optional render-heap expansion, lower RT/GI quality tier, or TAA2U instead of PSSR. |
| **Performance / graphics** | `motion_blur`, `low_shadows`, `low_reflections`, `low_water`, `low_ssao`, `low_sssr`, `particle_density_pct`, `low_volumetric`, `lod_scale`, `low_bvh` | Optional reductions to motion blur, shadow quality, reflection resolution, Water Wave FFT work, SSAO sample count, volumetric quality, draw distance, and RT BVH quality. |
| **Base PS5 high resolution** | `base_highres` | Experimental heap expansion for higher internal resolution on base PS5. |
| **Fork-specific / guarded** | `site1_swapchain_cadence_120`, `weather_fix`, `skip_intro`, `first_person`, `no_vignette`, `no_depth_of_field`, `no_lens_flare` | Experimental cadence override, story-aware weather restoration, intro skip, first-person camera toggle, and visual fixes. |
| **Stability / runtime** | `close_fix`, `daemon` | Game-close error fix and one-shot or persistent background operation. |

The defaults are `fps=60`, `res_pct=50`, `refresh_hz=60`, `weather_fix=1`, `close_fix=1`, `motion_blur=1`, and `fg_probe=0`; the other optional tweaks default to `0`. The weather restoration and close-game fix are enabled by default. Startup/camera patches, visual fixes, performance reductions, heap expansions, Pro alternatives, the SITE1 override, and NativeFG are opt-in. The `fwTimer` floor patch is independent of `fps` and is always applied when its guarded code sites match.

**Version guards matter:** `weather_fix`, `skip_intro`, `first_person`, `no_vignette`, `no_depth_of_field`, and `no_lens_flare` are specifically guarded for `PPSA38500` AppVer `01.002.001`. Each group preflights its exact original bytes, verifies writes, and rolls back touched sites if a later write/readback fails. A mismatch causes the relevant group to be skipped; a setting is not a promise that a patch applies to another title or game build.

See **[SETUP.md](SETUP.md)** for additional configuration notes and **[SETTINGS.md](SETTINGS.md)** for recommended presets. This README documents the current `fg_probe` option and current `fwTimer` behavior.

On first run, the payload creates `/data/gtavi-unlockfps/fps.txt`:

```ini
fps=60
res_pct=50
refresh_hz=60
site1_swapchain_cadence_120=0
weather_fix=1
skip_intro=0
first_person=0
no_vignette=0
no_depth_of_field=0
no_lens_flare=0
output_res=0
pro_rt_half=0
daemon=0
pro_highres=0
close_fix=1
pro_taa2u=0
motion_blur=1
low_shadows=0
low_reflections=0
low_water=0
low_ssao=0
low_sssr=0
particle_density_pct=0
low_volumetric=0
lod_scale=0
low_bvh=0
base_highres=0
fg_probe=0
```

Edit over FTP without rebuilding (out-of-range values are logged and fall back to their defaults):

| Option | Values | Default | What it does |
| --- | --- | --- | --- |
| **`fps`** | `0` (stock), `30`–`120` | `60` | `0` keeps the game's native FPS cap; `30`–`120` sets the target cap. The payload independently patches the `fwTimer` minimum/target floor to `1/3000s` (`0x39aec33e`) when the guarded sites match, including when `fps=0`. On a **60 Hz** TV, `30` locks to 30 FPS and `60` unlocks up to 60 FPS. On a **120 Hz** TV with `refresh_hz=120`, `40` FPS and higher targets are available. |
| **`fg_probe`** | `0` / `1` | `0` | *(Experimental)* Enables NativeFG: motion-vector-based GPU frame generation with a third VideoOut buffer and paced generated-frame presentation. Intended for 30→60 or 40→80 modes. Keep `0` unless testing NativeFG. |
| **`res_pct`** | `0`, or `25`–`100` | `50` | Internal rendering resolution (% of output). Lower = higher FPS, higher = sharper image. `50` = 1080p (default), `0` = game default. |
| **`refresh_hz`** | `60` / `120` | `60` | Match your console's output refresh rate. Keep `60` on normal TVs; set **`120`** only if you force 120 Hz via [ps-patch-system](https://github.com/illusionyy/ps-patch-system) *(using `120` on a 60 Hz TV will cut FPS in half)*. |
| **`site1_swapchain_cadence_120`** | `0` / `1` | `0` | Experimental independent SITE1 immediate override to `120` (`B8 78 00 00 00 90`). It is not equivalent to `refresh_hz=120`, does not force HDMI 120 Hz, and is not a complete 120 FPS unlock. Keep off unless specifically testing this site. |
| **`weather_fix`** | `0` / `1` | `1` | Uses ZiZc3's story-aware Weather fix v3.3 on **GTA VI `PPSA38500`, AppVer `01.002.001`**. Installs a 506-byte routine plus one hook using exact original-byte checks, readback, and rollback on failure. Set `0` to disable. |
| **`skip_intro`** | `0` / `1` | `0` | *(PPSA38500 `01.002.001` only)* Skips the Rockstar intro logos at startup. Exact two-site patch group; set `1` to enable. |
| **`first_person`** | `0` / `1` | `0` | *(PPSA38500 `01.002.001` only)* Enables the on-foot first-/third-person camera toggle with **R3 + D-pad Right**. It does not force first-person permanently. |
| **`no_vignette`** | `0` / `1` | `0` | *(PPSA38500 `01.002.001` only)* Removes the vignette at the two upstream-identified driving/aiming sites. The two-site group requires exact original bytes and verifies readback. |
| **`no_depth_of_field`** | `0` / `1` | `0` | *(PPSA38500 `01.002.001` only)* Disables depth of field using the upstream one-byte change, with exact original-byte check and readback. |
| **`no_lens_flare`** | `0` / `1` | `0` | *(PPSA38500 `01.002.001` only)* Applies the upstream three-site lens-flare patch with exact original-byte checks and readback. The upstream patch source notes its timecycle slot is shared with a bloom setting; confirm the visual scope in-game. |
| **`output_res`** | `0` / `1440` / `1080` | `0` | *(Experimental)* Changes the game's output resolution (`0` = 4K, `1440` = 1440p, `1080` = 1080p) instead of upscaling to 4K. Useful for 1080p/1440p monitors or extra FPS. |
| **`pro_rt_half`** | `0` / `1` | `0` | *(Experimental, PS5 Pro)* Forces the GlobalIlluminationQuality tier to 0 at all four reader sites, reducing RT/GI workload while keeping PSSR and normal ocean water. |
| **`pro_highres`** | `0` / `1` | `0` | *(PS5 Pro, 4K output)* Expands PS5 Pro video memory at startup so you can use `res_pct` above `66` (up to `90` / native 4K) without crashing. |
| **`close_fix`** | `0` / `1` | `1` | Prevents the **`CE-108255-1`** error popup when closing the game (`1` = enabled by default). |
| **`pro_taa2u`** | `0` / `1` | `0` | *(Experimental, PS5 Pro)* Uses standard TAA upscaling instead of PSSR on PS5 Pro — can improve FPS or reduce shimmering on trees/foliage. |
| **`motion_blur`** | `0` / `1` | `1` | `0` disables motion blur; `1` keeps the game default. |
| **`low_shadows`** | `0`–`3` | `0` | *(Experimental)* `1` lowers the shadow map tier; `2` also reduces soft-shadow filtering; `3` additionally disables dynamic and LOD ray-traced shadows. |
| **`low_reflections`** | `0` / `1` | `0` | *(Experimental)* Reduces the environment reflection map from 256 to 128. |
| **`low_water`** | `0` / `1` | `0` | *(PPSA38500 01.002.001 only)* Reduces Water Wave FFT work using an exact five-byte instruction patch. |
| **`low_ssao`** | `0` / `1` | `0` | *(PPSA38500 01.002.001 only)* Changes the complete `SetSSAOQuality` numerator instruction from `15` to `7`; the setter retains the cap on later settings changes. |
| **`low_sssr`** | `0` / `1` | `0` | *(PPSA38500 01.002.001 only)* Forces the per-frame SSSR tier selection to Tier 1 using the verified branch patch. |
| **`particle_density_pct`** | `0`, or `25`–`100` | `0` | *(PPSA38500 01.002.001 only)* Sets ParticleDensity to the requested percentage; the ApplySettings patch preserves it without polling. |
| **`low_volumetric`** | `0` / `1` | `0` | *(Experimental)* Lowers volumetric raymarch and lighting quality independently of reflection-map resolution. |
| **`lod_scale`** | `0`, or `50`–`100` | `0` | *(Experimental)* Scales draw distance to the selected percentage; can reduce CPU and GPU load. |
| **`low_bvh`** | `0` / `1` | `0` | *(Experimental)* Reduces ray-tracing BVH quality to lower CPU/GPU RT overhead. |
| **`base_highres`** | `0` / `1` | `0` | *(Experimental, Base PS5)* Expands video memory on base PS5 at startup so you can test `res_pct` above `67` without crashing. |
| **`daemon`** | `0` / `1` | `0` | `0` = runs once and closes after patching; `1` = stays in the background and automatically re-patches if you restart the game. |

### `res_pct` Reference Values (4K Output)

> **Memory limit for high `res_pct`:** With default settings, going above **`67%`** on base PS5 or **`66%`** on PS5 Pro will crash the game on startup due to its built-in memory limit. To go higher (e.g. `70`–`100`), enable **`pro_highres=1`** (PS5 Pro, 4K output) or **`base_highres=1`** *(experimental, base PS5)* and load the payload **before** starting the game.

| `res_pct` | Internal Resolution (at 4K `output_res=0`) | Notes |
| --- | --- | --- |
| `67` | `2574×1448` | **Stock PS5 Fat/Slim** (`TAA2U`). Crashes on **PS5 Pro** unless `pro_highres=1` is enabled (use `0` for stock PS5 Pro `2560×1440`). |
| `60` | `2304×1296` | Sharper middle ground (safe upper limit tested on **PS5 Pro** PSSR). |
| `55` | `2112×1188` | Balanced middle ground between 1080p and 1440p (works on PS5 & PS5 Pro). |
| **`50`** | **`1920×1080`** | **Default** — ~44% fewer pixels than base PS5 stock, keeps all other graphics settings 100% stock. |
| `25`–`49` | `960×540` – `1884×1060` | **Experimental** (e.g. `33` ≈ `720p`; softer image / more upscaling shimmering). |
| `0` | Stock (`2560×1440` PS5 / `2560×1440` Pro) | Leaves internal resolution completely untouched. |

> **Not sure what to pick?** See **[SETTINGS.md](SETTINGS.md)** for ready-to-use presets for **PS5 Fat/Slim** & **PS5 Pro** and how to combine `output_res` with `res_pct`.

Logs are saved to `/data/gtavi-unlockfps/gtavi-unlockfps.log`.

## Thermals & Temperatures

Unlocking the 30 FPS cap (especially combined with a lower `res_pct`) removes the idle time between frames, so the PS5 CPU/SoC runs at sustained full load—similar to native 60 FPS titles. Seeing **5–8 °C higher CPU temperatures** compared to stock 30 FPS is completely expected.

* The PS5's Zen 2 APU is rated up to ~100–105 °C `TjMax` and has built-in hardware thermal protection (overheating warning and automatic shutdown well before damage can occur).
* However, if your console reaches **~88–90 °C** (especially if it already runs at 80–83 °C at stock 30 FPS), it usually points to **dust buildup, restricted airflow, or dry/shifted liquid metal** on older PS5 Fat units.
* **Recommended steps if temps are high:**
  * Adjust your fan curve / lower the target temperature via **etaHEN / PS5 Fan Control**.
  * Ensure the console has open ventilation and clean the heatsink/fan of dust.
  * Optionally raise `res_pct` (e.g. `55`–`60`) or lower `fps` in `fps.txt` to reduce sustained CPU load.

## How It Works

* Watches running `eboot.bin` processes strictly for `PPSA01547`, `PPSA29660`, and `PPSA38500` without touching memory of system apps or other titles.
* Resolves the game's ASLR base address and verifies **64 bytes of surrounding context** at every patch site before writing (see [`src/gtavi-unlockfps.c`](src/gtavi-unlockfps.c) for exact RVAs).
* **FPS cap and `fwTimer`:** When `fps` is nonzero, patches both target FPS writer sites. Independently, it patches the guarded `fwTimer` minimum/target floor to `1/3000s` (`0x39aec33e`) so game speed remains correct above 30 FPS. With `fps=0`, the native FPS cap is retained while the `fwTimer` patch remains active.
* **TAA2U & PSSR Render Resolution Scale:** Patches the internal render-scale path for base PS5 (`TAA2U`) and PS5 Pro (`PSSR`). The selected internal width and height are aligned to multiples of four to avoid reflection-buffer edge artefacts at certain `res_pct` values.
* **NativeFG (`fg_probe=1`):** Installs the guarded runtime and upscaler/VideoOut hooks, registers a third output buffer, dispatches the embedded Oberon compute shader using game motion-vector data, and paces generated flips with GPU-fence and queue-state checks. It is opt-in and experimental.
* **Weather fix (`weather_fix=1`):** Uses ZiZc3's story-aware Weather fix v3.3 for `PPSA38500` AppVer `01.002.001`. It installs a 506-byte routine and one hook after preflighting both original-byte signatures; writes are read back and touched sites are rolled back if installation fails.
* **Startup / camera patches (`skip_intro`, `first_person`):** Optional ZiZc3 patches for `PPSA38500` AppVer `01.002.001`. `skip_intro=1` skips the Rockstar logo movie; `first_person=1` enables R3 + D-pad Right to toggle first/third person on foot. Both default to `0` and use exact-byte preflight, readback, and rollback.
* **Visual fixes (`no_vignette`, `no_depth_of_field`, `no_lens_flare`):** Optional ZiZc3 patches for `PPSA38500` AppVer `01.002.001`. Each option is an independent exact-byte group; unknown or mixed memory states are refused, and every write is checked by readback. All three default to `0` (off).
* **Close-Game `CE-108255-1` Fix (`close_fix=1`):** Bypasses the synchronous `SAVEDATAA00` / `SPACECHECK00.dat` probe (`0x65742c0`) so closing GTAVI no longer triggers `CE-108255-1`.
* **Early Boot Freeze & Optional Tweaks:** Uses `SIGSTOP`/`SIGCONT` before engine init when boot-time options are enabled (`pro_highres`, `base_highres`, `output_res`, `pro_rt_half`, `pro_taa2u`, `motion_blur=0`, `low_shadows`, `low_reflections`, `low_water`, `low_ssao`, `low_sssr`, `particle_density_pct`, `low_volumetric`, `lod_scale`, `low_bvh`, plus `refresh_hz=120` flip-rate dividers).
* Uses kernel DMAP page-table writes on FW >= 8.40, or `mdbg_copyin` on older firmwares.

## Building from Source

### Docker (macOS / Linux / Windows)
```sh
chmod +x build.sh
./build.sh
```
The compiled `.elf` is written to `src/GTAVI UnlockFPS_v1.22-exp5.elf`.

### Local `ps5-payload-sdk`
```sh
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
cd src
make
```

### GitHub Actions
Every code push builds the payload via [`.github/workflows/build.yml`](.github/workflows/build.yml). Feature branches upload a CI artifact only; release publishing and `repo.json` updates are restricted to `main`.

## Credits

* **[armanate](https://github.com/armanate/rdr2-60fps-runtime-patcher)** — runtime payload architecture, process/context verification, and DMAP page-table write logic.
* **[OverkillLabs3](https://github.com/OverkillLabs3)** — `pro_highres` PS5 Pro heap expansion, even render-resolution rounding (`compute_resolution`), and resolution unit tests ([PR #16](https://github.com/HSgod/ps5-fpsunlocker-gta6/pull/16)).
* **Criminai** — additional `fwTimer` / region offsets referenced from the XML patch.
* **[ZiZc3](https://github.com/ZiZc3/VI-Patch)** — story-aware Weather fix v3.3, first-person camera toggle, skip-intro-logo patch, and visual patch groups for GTA VI `PPSA38500` AppVer `01.002.001`.
* **[Eizovoid](https://github.com/Eizovoid/gta-vi-ps5-patches)** — root-cause lead for the `CE-108255-1` close-game error (reimplemented here as a full `SPACECHECK00.dat` probe bypass).
