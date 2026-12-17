# OFXR-DLSSNR-AMD v11

[简体中文](README.zh-CN.md)

> **📦 The runtime bundle (the part you can actually play with) is not in this repo — download it from [Releases](../../releases).**
> This repo holds only **source + development docs + licences + checksums**. The three `.bin` model files total about 580 MB and exceed GitHub's 100 MB per-file limit, so they are shipped together with the runtime as a zip in the Release assets.
>
> | What you want | Where to get it |
> |---|---|
> | Just use it → unzip and play | Releases → `OFXR-DLSSNR-AMD-v11-runtime.zip` |
> | Modify the code | This repo: `src\layer-ofxr-v010` (OpenXR layer) + `src\forwarder-dlssnr` (DLSS5 NR forwarder) |
> | See how it works | This repo: `开发文档\` |
> | Verify a download | `SHA256SUMS.txt` in this repo and the sha256 on the Release page |

---

**Enable DLSS5 Neural Rendering (NR) + a fixed foveated crop for OpenXR VR games on AMD GPUs.**

This is an **OpenXR API layer** approach: no game files are modified, the OpenXR runtime is not replaced, and nothing is injected into the process. The layer hooks into OpenXR and, on every frame, hands a central region of the eye image to a DLSS5 network running on a separate Vulkan device for upscaling/reconstruction, then writes the result back into the eye texture. Because only a foveal centre patch is processed, the cost stays manageable and the periphery remains the original image.

---

## 1. What this is / how it differs from upstream OFXR-Bridge

The project has two parts, **each with a different upstream**:

- **OpenXR layer** (`XR_APILAYER_XRFrameBridge_diagnostic.dll`): a derivative of [OFXR-Bridge](https://github.com/tig3rmast3r/OFXR-Bridge) (LGPL-3.0-or-later, by tig3rmast3r). The upstream was an **optical-flow frame-generation** layer; this version turns it into a **Neural Rendering (NR) layer**.
- **DLSS5 NR forwarder** (`nvngx.dll_dlssnr.dll`): based on **[DLSSNR-AMD](https://gitlab.com/mochizuki0323/DLSSNR-AMD)** (by mochizuki0323, **MIT**) — an open-source project that reimplements NVIDIA DLSS5's NR network as Vulkan compute shaders and runs it on AMD RDNA4. This version packages it as the `nvngx.dll_dlssnr.dll` loaded by the OFXR layer (v10-soften: adds edge softening to remove the seam at the foveal boundary). The forwarder includes the colour composition and Passes shaders from [RenoDX-DLSS5-Generic](https://github.com/PEQHUB/RenoDX-DLSS5-Generic) (MIT).

| Component | Upstream | This version (v11) |
|---|---|---|
| Layer `XR_APILAYER_XRFrameBridge_diagnostic.dll` | OFXR-Bridge (LGPL-3.0) | **D3D11/D3D12 neural rendering + fixed foveated crop** (`d3d11-nr` branch, 606,720 B, MD5 `54F157B67EFDF32686E044A0E99D841E`) |
| Backend `nvngx.dll_dlssnr.dll` | **DLSSNR-AMD** (MIT) | **DLSS5 NR forwarder (AMD / Vulkan)**, v10-soften, 10,225,708 B, MD5 `25D347B46AE532D546826E83EF82C050` |
| Model resources | NVIDIA (proprietary, see appendix) | 3 neural network models (~580 MB, see appendix and `LICENSE-与许可声明.md`) |
| Tray `OFXRBridgeTray.exe` | OFXR-Bridge official v0.3.3 | Third-party mod **v0.1.0 (V059)**, deploys this bundle's `ofxr\` into the runtime directory and registers the OpenXR layer |

> ⚠️ **This version does NR (Neural Rendering) only — no Frame Generation.** For frame generation, use the official upstream OFXR-Bridge.
> The `dlssnr` in the name = DLSS Neural Rendering, not DLSS frame generation.

---

## 2. System requirements

- **GPU: AMD Radeon RX 9000 series (RDNA4 / gfx1201)**, tested on an **RX 9070 XT**. Other AMD cards may work but are unverified; NVIDIA cards are not supported by this forwarder (use the upstream OFXR-Bridge NVIDIA backend).
- **OS:** Windows 10 / 11 x64.
- **Runtime:** Microsoft Visual C++ 2015–2022 Redistributable (x64).
- **Headset / runtime:** any OpenXR headset and runtime (Virtual Desktop VDXR, Quest Link, SteamVR's OpenXR, etc.; most testing was done on VDXR).
- **Games:** VR games that go through OpenXR. Verified: **D3D11 engine games (VaM)**; for the D3D12 / UEVR path see "Verification status" in section 6.
- **Disk:** about 540 MB fully extracted (runtime) / 36 MB (source).

---

## 3. Package layout

```
发布\
├─ README.md                     ← this file (README.zh-CN.md = Chinese)
├─ 安装说明.md                    ← step-by-step install/uninstall
├─ CHANGELOG.md                  ← version history
├─ LICENSE-与许可声明.md          ← licences and third-party notices
├─ SHA256SUMS.txt                ← checksums for all files
│
├─ OFXR-DLSSNR-AMD-v11-runtime\  ← runtime + all dependencies (extract and use)
│   └─ OFXR-Bridge\
│       ├─ OFXRBridgeTray.exe            ← tray app (double-click)
│       ├─ README.md / LICENSE / THIRD_PARTY.md / LICENSES\   ← upstream docs and licences
│       └─ ofxr\                         ← everything the tray deploys into the runtime directory
│           ├─ XR_APILAYER_XRFrameBridge_diagnostic.dll   ← OpenXR layer (NR + crop)
│           ├─ nvngx.dll_dlssnr.dll      ← DLSS5 NR forwarder (AMD)
│           ├─ nvngx_dlssnr.dll          ← same file copy (the layer loads this name)
│           ├─ nr_fovea.txt              ← crop region config (plain numbers, 8 lines)
│           ├─ nr_fovea_说明.txt          ← how to edit that file (Chinese)
│           ├─ nr_layers.ini             ← multi-layer NR parameters
│           ├─ nr_debug.txt              ← debug/tint switches
│           ├─ dlssnr-amd.ini            ← forwarder config (network, logging, …)
│           └─ dlssnr-amd\               ← model and shader resources (~490 MB)
│               ├─ CC_SMALL_FP8_OPTIMIZED.bin   ← default network (fast)
│               ├─ CC_SILVER_AARDWOLD.bin       ← high-quality network
│               ├─ CC_SMALL_FP8.bin             ← spare network
│               ├─ aco\  CC_SMALL_FP8_OPTIMIZED\  shaders\
│               └─ dlssnr-amd.default.ini
│
├─ OFXR-DLSSNR-AMD-v11-source\   ← full source (build / audit / modify yourself)
│   ├─ layer-ofxr-v010\          ← OpenXR layer source (branch d3d11-nr)
│   ├─ forwarder-dlssnr\         ← DLSS5 NR forwarder source
│   │   ├─ windows\              ← sources + build scripts
│   │   └─ toolchain\Vulkan-Headers\   ← Vulkan headers needed for the build
│   └─ patches\optional-reason-log.patch   ← optional diagnostics patch
│
└─ 开发文档\                      ← design notes, implementation/verification reports, build reports
    ├─ REPO.md  ARTIFACTS.md  转交文档.md  开发文档-DLSSNR-AMD.md
    ├─ D3D11-NR-实现与验证报告.md
    ├─ VaM-OFXR-NR-实机收尾日志.md
    ├─ FallenDoll-OFXR-NR-开发日志.md
    ├─ 设计稿\        (Plan A edge softening, Plan B diamond rotation, theory check, headless test env)
    └─ 构建报告\      (25 rounds of build/debug reports)
```

**You only need `OFXR-DLSSNR-AMD-v11-runtime\` to get started.** Source and docs are for people who want to modify or audit the code.

---

## 4. Quick start (TL;DR)

1. Extract the whole `OFXR-DLSSNR-AMD-v11-runtime\OFXR-Bridge\` folder to a **writable** directory (e.g. `C:\OFXR`).
2. Double-click `OFXRBridgeTray.exe` → its icon appears in the system tray.
3. Right-click the tray icon → **Arm bridge until manual disarm**. The tray deploys the full `ofxr\` contents to `%LOCALAPPDATA%\OFXR Bridge\RuntimeLayer\<version>\` and registers the OpenXR implicit layer.
4. **Start the game normally** (don't run as administrator unless the tray is also running as administrator — see section 7).
5. In VR, check whether `%LOCALAPPDATA%\OFXR Bridge\RuntimeLayer\<version>\nr.log` shows `[nr] process #...: ran=1 ...` — if so, NR is active.
6. In game: **PageUp** toggles NR (on by default), **PageDown** toggles frame generation, **Ctrl+F11** cycles the network model. See the in-game hotkeys table in section 5.

Detailed steps, configuration and uninstall: see **`安装说明.md`**.

---

## 5. Configuration quick reference

| To change | Edit | Notes |
|---|---|---|
| Crop size / vertical offset | `nr_fovea.txt` | **Plain numbers only, one per line, exactly 8 lines.** Line 1 = crop edge length (default 1600), line 3 = vertical offset (default 200). Wrong values will cost frames. See `nr_fovea_说明.txt` |
| Network / logging / other | `dlssnr-amd.ini` | `[Network] Model` defaults to `CC_SMALL_FP8_OPTIMIZED` |
| Multi-layer stacking | `nr_layers.ini` | `[Layers] Count = 1` (1–4), independent parameters per layer |
| Debug tinting | `nr_debug.txt` | `0`=off; `1..7` tint different regions |

> ⚠️ **Never put comments or blank lines in `nr_fovea.txt`**: the layer parses it line by line with `atoi`; a comment line reads as `0` → crop disabled → whole eye rendered → heavy frame drops.

Edit the copy in the **runtime directory** (`%LOCALAPPDATA%\OFXR Bridge\RuntimeLayer\<version>\`) for day-to-day changes. The install source on the desktop is not read while the game runs.

### In-game hotkeys (NR toggles)

| Key | Action | Where from / editable? |
|---|---|---|
| **PageUp** | **Turn Neural Rendering (NR) on / off**, on by default | Built into the layer (`openxr_layer.cpp` polls `VK_PRIOR` every frame), **fixed, not editable**; writes `[switch] neural rendering ON/OFF` to `nr_probe.log` on toggle |
| **PageDown** | Toggle frame generation, on by default | Built into the layer (`VK_NEXT`), **fixed, not editable**; this version has no frame generation so it usually has no visible effect; log line `[switch] frame generation ON/OFF` |
| **Ctrl+F11** | **Cycle through the available networks** (compare quality/performance of models; a beep plays on switch) | `dlssnr-amd.ini` → `[Network] Hotkey` (empty = no hotkey; format: `Ctrl`/`Shift`/`Alt` + one key, e.g. `Alt+F9`) |

Notes:

- **PageUp is the one you will use**: works while NR is on; press once to turn it off, again to turn it back on. It is polled by the layer with `GetAsyncKeyState` every frame, so **it works even when the game window has no focus** (unlike ordinary hotkeys that need the window foreground).
- All three keys only affect **the current run**; a game restart restores the defaults (NR on, default network `CC_SMALL_FP8_OPTIMIZED`).
- On laptop keyboards without dedicated PageUp/PageDown use the `Fn` combos; these two keys are hard-coded in the layer — changing them means editing source `openxr_layer.cpp:518-526` and rebuilding (`VK_PRIOR`/`VK_NEXT`).
- The forwarder also has an **NR Control GUI menu** (`[NRControl] MenuKey`, default **End**, this bundle `Language=zh-CN`). It was originally meant for the OptiScaler / ReShade injection route (drawn on the game swapchain's Present); **whether it can pop up on this OpenXR-layer route is untested — go by PageUp / Ctrl+F11**.

---

## 6. Verification status (please repeat this honestly)

| Engine / game | Status | Evidence |
|---|---|---|
| **D3D11 (VaM)** | ✅ **Verified, NR hit rate 99.0%** | On hardware: `asked 17672, ran 17495 (99.0%), passed through 177`; `nr.log` `[nr] process #18000: ran=1 1600x1600 at 222,622 (0.24 ms)` |
| **D3D12 (UEVR-type, e.g. Fallen Doll)** | ⚠️ **Path works and the network runs, but the on-screen NR effect is not finally confirmed** | The network does execute (`process #293 ran=1`, `564 evaluations ran the network`), but whether the picture visibly improves on hardware is still undecided; the log also has an unlocated `EXCEPTION_ACCESS_VIOLATION` |
| **Greyish image** | ℹ️ **Not a bug** | Inherent to the DLSS5 model, not a colour-format problem |
| **Crop boundary seam** | ✅ Solved | v10-soften "Plan A edge softening", controlled by line 8 of `nr_fovea.txt` (default 320) |

> If you confirm it works in a D3D11 game, or find a D3D12 game where it clearly has an effect, feedback is welcome and we will update this table. Please **do not** claim D3D12 is fully working without on-hardware verification.

---

## 7. FAQ

**Q: Armed but no effect in game?**
1. Make sure the game really goes through OpenXR (not falling back to SteamVR/OpenVR).
2. Make sure `%LOCALAPPDATA%\OFXR Bridge\RuntimeLayer\<version>\nr.log` has new writes and `ran=1` lines. None → the layer is not loaded.
3. The most common cause: **the game runs as administrator while the tray is normal user**. The Khronos OpenXR loader does **not read the HKCU registry** in a **high-integrity (administrator)** process, while the tray's layer registration is written to HKCU → the elevated process cannot see the layer. Fix: run both at normal privilege, or both as administrator (and register in only one registry hive — see below). The upstream README says it too: *"Do not run the game as administrator unless the tray is running at the same integrity level."*

**Q: I manually registered the layer in both HKLM and HKCU and the game crashed / fell back to SteamVR?**
The same layer manifest registered in both HKLM and HKCU **is not de-duplicated**; it loads twice → `StackOverflowException ... OpenXRLoaderBase.CreateSubsystems` → OpenXR initialization fails → the game falls back to SteamVR. **Keep exactly one registration at all times.**

**Q: The image is greyish.** Normal — a DLSS5 model characteristic.

**Q: Changed `nr_fovea.txt` but nothing happened?** You must restart the game; and the file may only contain numbers.

**Q: Does it do frame generation?** This bundle does NR only, no frame generation. For frame generation use upstream OFXR-Bridge.

---

## 8. Building from source

- **Layer**: see the build commands in `开发文档\REPO.md` (CMake + VS2022 x64, `-DXRFG_BUILD_LAYER=ON`). Source in `OFXR-DLSSNR-AMD-v11-source\layer-ofxr-v010\`.
- **Forwarder**: source in `OFXR-DLSSNR-AMD-v11-source\forwarder-dlssnr\windows\`, build scripts in `windows\build\` (Python/sh + Vulkan-Headers, cross-compiles `nvngx.dll_dlssnr.dll`). Needs a Vulkan SDK and the matching toolchain — advanced.
- The optical-flow forwarder's build environment is unusual (the original project cross-compiles a Windows DLL on Linux); normal users **do not** need to build anything — just use the prebuilt DLLs in `runtime`.

---

## 9. Licence

- This derivative as a whole is under **LGPL-3.0-or-later** (inherited from upstream OFXR-Bridge).
- Third-party components (AMD FidelityFX Optical Flow, Khronos OpenXR SDK, NVIDIA Optical Flow headers, Vulkan-Headers, etc.) keep their own licences.
- Full licence texts and notices: **`LICENSE-与许可声明.md`** and `OFXR-DLSSNR-AMD-v11-runtime\OFXR-Bridge\{LICENSE,THIRD_PARTY.md,LICENSES\}`.

---

## 10. Credits

- **OFXR-Bridge** — tig3rmast3r (https://github.com/tig3rmast3r/OFXR-Bridge, LGPL-3.0-or-later) — the OpenXR layer and tray
- **DLSSNR-AMD** — mochizuki0323 (https://gitlab.com/mochizuki0323/DLSSNR-AMD, MIT) — the DLSS5 NR network reimplementation on AMD Vulkan (the core of this bundle's forwarder)
- **RenoDX / RenoDX-DLSS5-Generic** — PEQHUB (https://github.com/PEQHUB/RenoDX-DLSS5-Generic, MIT) — NR colour composition and Passes shaders
- **OptiScaler** — NR-related framework/shaders (GPL-3.0)
- **AMD FidelityFX** — Optical Flow / FSR components (MIT)
- **Khronos Group** — OpenXR SDK, Vulkan-Headers (Apache-2.0 / MIT)
- **NVIDIA** — Optical Flow SDK interface headers (MIT-style); DLSS Neural Rendering network weights belong to NVIDIA (proprietary, see appendix)

---

## Appendix: where the model files (CC_*.bin) come from and their licensing

`dlssnr-amd\` contains 3 neural network model files. Their **weights come from NVIDIA's DLSS Neural Rendering (DLSS5 NR) network, proprietary to NVIDIA, not open source**. This project (and its upstream [DLSSNR-AMD](https://gitlab.com/mochizuki0323/DLSSNR-AMD)) only repacks these weights into a container that runs on AMD GPUs (`NRMODEL1` format) — they are **not NVIDIA original files**.

| File | Size | Source / notes |
|---|---|---|
| `CC_SMALL_FP8.bin` | 113,917,248 B | Base network. Weights extracted from **NVIDIA's official `nvngx_dlssnr.dll` (310.9.16 runtime)** and repacked in the `NRMODEL1` container format (599/255 records, SHA-256 verified per record) |
| `CC_SILVER_AARDWOLD.bin` | 147,756,560 B | Another base network (310.8.0 model, higher quality). Also extracted from NVIDIA's official `nvngx_dlssnr.dll` and repacked |
| `CC_SMALL_FP8_OPTIMIZED.bin` | 113,959,767 B | **Refit / int4-quantised optimized version** of `CC_SMALL_FP8` (the default network of this bundle); restored at install time from the base network + a "delta file" in the bundle (each changed entry XORed with the original, `NRXDIFF1`); does not itself contain the full NVIDIA weights |

Additional notes:

- **Authorship / copyright**: the weights above are copyright **NVIDIA**. The repacking, fitting and quantisation tools (`dlssnr_extract_model.exe` / `extract_model.sh`, `delta_weights.py`, …) belong to the upstream [DLSSNR-AMD](https://gitlab.com/mochizuki0323/DLSSNR-AMD) toolchain (its Linux-side tools are not included in this source bundle; this release contains only the Windows-side build).
- The two `_OPTIMIZED` versions are refit / quantised optimised weights derived from the corresponding base network; they only speed things up and do not change their NVIDIA origin.
- The official releases of upstream OFXR-Bridge and DLSSNR-AMD **never bundle any model** — they tell users to extract from their own driver's `nvngx_dlssnr.dll`. To make it work out of the box for AMD users, this bundle pre-ships these extracted/repacked containers, **for personal, non-commercial use only — do not redistribute or use commercially**.
- If you are NVIDIA or a related rights holder and consider shipping these weights inappropriate, contact us through the release channel and we will remove them immediately.

---

## 11. Disclaimer

This software is an experimental project provided "as is", without warranty of any kind. It may cause game crashes, image corruption, frame drops or failure to start. Use at your own risk. The publisher and authors are not liable for any loss caused by using this software. Do not use it in violation of any game's terms of service or local law.
