<p align="center">
  <img src="logo.png" alt="Winlator OctaFX" width="600">
</p>

# Winlator OctaFX

My personal fork of [Winlator Ludashi](https://github.com/StevenMXZ/Winlator-Ludashi) where I tinker with running Windows games smoother on Android (ARM64) — mostly playing around with Vulkan frame interpolation, tighter frame pacing, Arm ASR upscaling experiments, and keeping memory/sync sane on Adreno phones.

Built on top of awesome work by [brunodev85](https://github.com/brunodev85/winlator), [Pipetto-crypto](https://github.com/Pipetto-crypto/winlator), and [StevenMXZ](https://github.com/StevenMXZ/Winlator-Ludashi).

> **Heads up:** This is a tinkerer's hobby fork, not a commercial release. Expect rough edges and experimental features while things evolve.

---

## What's Different in OctaFX

### 1. Frame Generation (Two Backends)
- **Mode 1 — Adreno GPU Compute (`lsfg_interpolate.comp`):**
  Runs a validated Khronos SPIR-V compute shader directly on the GPU (16×16 workgroups, push constants, HUD preservation). Uses a 3-binding descriptor layout (prev frame, current frame, output storage image) and zero-copy `AHardwareBuffer` imports with refcounting and a bounded 8-image cache.
- **Mode 2 — OctaFX Motion Engine (ARM NEON SIMD):**
  Multi-threaded block-matching motion estimation on the CPU using 128-bit NEON instructions with a branch-free interior SAD path and `parallelFor` batching (slice 0 runs on the caller thread to cut lock contention). Includes a 3×3 median filter for smoothing and basic HUD/crosshair protection so static UI doesn't smear during camera pans.

### 2. Arm ASR Upscaling Integration (new in `v1.2.0`)
- Vendored upstream **Arm Accuracy Super Resolution (ASR)** core with prebuilt 16-bit SPIR-V blobs for Android ARM64.
- Added `ArmASRContext` (Vulkan capability probing + scratch allocation) and `ArmASRTestPipeline` (3D procedural G-buffer with analytic depth, velocity, and jitter), wired through `VulkanXServerView` JNI hooks for on-device probing and benchmarking.

### 3. DisplayX Direct Presentation, Pacing & ADPF
- Uses Android `SurfaceControl` and `ASurfaceTransaction` to hand frames straight to `SurfaceFlinger`, skipping Android View redraw overhead.
- Monotonic nanosecond micro-pacing that targets midpoint deadlines, drops late/obsolete synthetic frames, and avoids holding back native frames.
- Reports actual active CPU/GPU work duration (excluding pacing sleep) to Android's **ADPF** Performance Hint API.
- Full `VkResult` checks, fence sync, and device-loss handling so buffers aren't torn down while still in flight.

### 4. DXVK Async & Memory Hygiene
- Pre-configures DXVK async pipeline compilation (`dxvk.enableAsync`, `dxvk.gpl`, `dxvk.gplAsyncCache`) in container configs to help cut down shader stutter in D3D9/10/11 games.
- Hooks Android `onTrimMemory` / `onLowMemory` to call `mallopt(M_PURGE)` and return unused heap pages back to the kernel, plus `android:largeHeap="true"` to keep `lmkd` a bit calmer under heavy games.

### 5. Clean Release Signing
- No keystores or passwords committed in the repo. `build.gradle` expects signing credentials via env vars or properties for official release builds.

---

## Quick Settings That Usually Work Well

| Setting | Starting Point | Why |
| :--- | :--- | :--- |
| **Graphics Driver** | Custom Turnip (Adreno 7xx) | Open-source Vulkan driver with better GMEM tile handling |
| **DXVK** | 2.4 / 2.3.1 / 1.10.3-async | Depends on the game — try switching if something glitches |
| **Frame Generation** | Mode 1 (GPU Compute) | Keeps interpolation work on the GPU instead of burning CPU cores |
| **Box64 / FEX Preset** | Performance or Stability | Use Stability when a game crashes or acts weird |
| **Audio Driver** | AAudio Native / PulseAudio | AAudio is usually lower latency |

---

## Building From Source

**Prerequisites:** Android NDK (`29.0.14206865` or r25c+), Android SDK (API 28–35), JDK 17, `glslang-tools`, `ninja-build`, `zstd`.

```bash
git clone https://github.com/octavia-23/Winlator-OctaFX.git -b 4.1
cd Winlator-OctaFX
./gradlew assembleRelease
```

The current release version is **`v1.2.0`** (check the [Releases page](https://github.com/octavia-23/Winlator-OctaFX/releases) for prebuilt APKs).

---

## Credits

This project only exists because of a massive stack of open-source work:
- **Winlator** — [brunodev85](https://github.com/brunodev85/winlator)
- **Winlator Bionic** — [Pipetto-crypto](https://github.com/Pipetto-crypto/winlator)
- **Winlator Ludashi** — [StevenMXZ](https://github.com/StevenMXZ/Winlator-Ludashi)
- **Arm ASR** — [Arm Limited](https://github.com/arm/accuracy-super-resolution-generic-library)
- **Wine** — [WineHQ](https://www.winehq.org/)
- **Box86 / Box64** — [ptitSeb](https://github.com/ptitSeb)
- **FEX-Emu** — [FEX-Emu Team](https://github.com/FEX-Emu/FEX)
- **Mesa (Turnip / Zink / VirGL)** — [Mesa3D](https://www.mesa3d.org) & [Danylo Piliaiev](https://blogs.igalia.com/dpiliaiev/)
