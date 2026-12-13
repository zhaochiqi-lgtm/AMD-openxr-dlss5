# CHANGELOG

本文件记录本项目（OFXR-Bridge → DLSS5 NR 改造）的版本演进。开发过程的详细构建/排查记录见 `开发文档\构建报告\`。

---

## v11 — 首个公开发布版（2026-12-13）

**打包：** 运行时本体 + 全部依赖 + 源码 + 开发文档（目录 + zip 双份）。

**运行时组成（已验证可用组合）：**
- OpenXR 层 `XR_APILAYER_XRFrameBridge_diagnostic.dll`
  - 606,720 B，MD5 `54F157B67EFDF32686E044A0E99D841E`
  - 源码分支 `d3d11-nr`，HEAD `e99b141`（2026-12-06）
- DLSS5 NR forwarder `nvngx.dll_dlssnr.dll` / `nvngx_dlssnr.dll`
  - 10,225,708 B，MD5 `25D347B46AE532D546826E83EF82C050`（v10-soften）
- 模型三件套：`CC_SMALL_FP8_OPTIMIZED.bin`（默认）、`CC_SILVER_AARDWOLD.bin`、`CC_SMALL_FP8.bin`

**本版能力：**
- D3D11 引擎 VR 游戏（VaM）神经网络渲染，实机命中率 99.0%
- 游戏内快捷键：**PageUp** 开/关 NR（默认开）、**PageDown** 开/关帧生成、**Ctrl+F11** 在可用网络间循环切换（`dlssnr-amd.ini` `[Network] Hotkey` 可改）
- 固定注视点裁剪（只处理光学中心一块，`nr_fovea.txt` 可调大小/位置）
- 方案 A 边缘软化（v10-soften）消除裁剪区边界接缝
- 多层 NR（`nr_layers.ini`，1–4 层叠加）
- PageUp 开关 NR

**已知限制：**
- D3D12 / UEVR 路径：网络能跑，但实机肉眼 NR 效果未最终确认（见 README 第六节）
- 画面偏灰 = DLSS5 模型特性，非缺陷
- 不含帧生成

**打包时做的整理：**
- 剔除全部 `*.bak*`、`*full-backup*`、`aco-cache\`、`pipeline.cache`（缓存，首次启动会重建）
- `*_grade_accel.spv` 已递归停用（改名为 `.spv.disabled`），避免 ACO 现场编译崩溃
- 配置统一采用实机验证过的 v059 版本（`nr_fovea.txt` 8 行 = 1600/0/200/0/0/90/0/320）
- 层源码还原为与已部署 DLL 对应的 HEAD 提交；未提交的 `reason: %s` 诊断日志作为 `patches\optional-reason-log.patch` 单独提供

---

## v10-soften（2026-12-01）— 最终可用的基线

- **方案 A 边缘软化**：在裁剪区边界做亮度渐变，消除「边界明暗接缝」。由 `nr_fovea.txt` 第 8 行（默认 320）控制，只被 forwarder 读取，**不需要换层 DLL**。
- forwarder MD5 `25D347B4…`（10,225,708 B）。
- **D3D11 神经网络渲染首次在 VaM 实机跑通**：`asked 17672, ran 17495 (99.0%), passed through 177`。
- 结论确认：**画面偏灰是 DLSS5 模型特性，不是缺陷**，停止追查。

## D3D11 NR 实现（v10 同期，层分支 `d3d11-nr`）

原 OFXR 层只在 D3D12 路径建 EyeProcessor / 填 d3d12_images，D3D11 游戏拿不到 NR。三处缺口修补：
- 新增 `create_d3d11_neural_rendering()`
- 新增 `begin/end_neural_source()` + `publish_source()`
- 新增 `XRFG_NR_ONLY=1` 显式开关、`destroy_neural_rendering()`（不能并入 `destroy_frame_generation_swapchains()`，否则清空 d3d12_images 导致 NR 全不跑）
- 新增 `acquire_shared_d3d12_device_for_d3d11()`（跨会话复用 queue，提交 `f4fa537`）
- 后续提交 `82eab7a`（多层 nr_layers）、`e99b141`（D3D12 不再默认 NR-only，改为必须显式 `XRFG_NR_ONLY=1`，防止 D3D12 游戏丢失帧生成）

## v4-subrect（历史基线，已被 v10 取代）

- 硬边界矩形裁剪（有明暗接缝）。
- 层 MD5 `914B9D96…`（579,584 B），forwarder `8F0C3FE1…`（10,210,632 B）。
- 当时的已知问题（接缝）已在 v10-soften 解决；当时误判的「发灰是色彩格式 bug」已在 v10 更正。

## v1–v9（历史，未发布）

逐轮探索：空间补齐、羽化、队列 evaluate、外围压缩、ACO 优化网络、方案 B 菱形旋转等。多数未达到可用标准（v5–v8 失败）。逐轮构建报告见 `开发文档\构建报告\`。

---

## 上游版本关系

- 上游 OFXR-Bridge：`v0.1.0 (internal build V059)`，作者 tig3rmast3r，LGPL-3.0-or-later。
- 上游 DLSSNR-AMD：作者 mochizuki0323，MIT（https://gitlab.com/mochizuki0323/DLSSNR-AMD）。
- 本项目的层是 OFXR-Bridge 的 fork（`deps/ofxr-v010`，分支 `d3d11-nr`）；forwarder 基于 DLSSNR-AMD 构建（DLSS5 NR over Vulkan compute + ACO），并封装为 OFXR 层加载的 `nvngx.dll_dlssnr.dll`。
