# OFXR 层 D3D11 神经渲染（DLSSNR-AMD）— 实现与验证报告

日期：2026-12-01
分支：`deps/ofxr-v010` → `d3d11-nr`
提交：`34a4b04`（实现）、`5fce6e1`（首次成功日志）、`f4fa537`（跨会话队列复用）、前置 WIP 快照 `af4e42d`
构建产物 MD5：`6BED16E65F2DA7CE940E64C00559E035`（当前部署；上一版 `D1B4F8F8`）

---

## 1. 结论先说

**OFXR 层现在能给 D3D11 游戏跑 NR 了，VaM 实机已验证收尾。**

MockXR 无头环境（纯 D3D11 OpenXR 会话，`XR_KHR_D3D11_enable`）里，层把应用释放的纹理经共享 D3D12
纹理交给 DLSSNR 网络，网络在原图上跑完再拷回应用自己的纹理：

- `nr.log`：`process #59: first frame the network answered: ran=1 1600x1600 at 550,360 (5.08 ms)`
- `dlssnr-amd.log`：`session: 382 evaluations ran the network, 55 passed the frame through`
- 像素级验证：应用纹理的**视口内部**有 23 000+ 像素被改写、**视口外部**基本不动（只剩软边过渡带），
  与「网络只处理中心方框」的预期一致（`nr_fovea.txt` 第 1 行 1600）

**VaM 实机（2026-12-01 21:07–21:12）：**

```
[nr] NR (no chain): asked 17672, ran 17495 (99.0 %), passed through 177
[nr]   longest stretch without NR: 1.7 s, ended 298 s ago,
       began with: building the network in the background; frames pass through until it is ready
```

`passed through` 的 177 帧全部落在建网等待期，建网完成后一帧都没再跳过。层侧 `nr.log`
里两个会话共用 `device=...AE575A0 / queue=...B0D3AF0`，`dll_calls` 一路涨到 8030。
`PageUp` 开关实测有效（NR 开/关画面可辨）。

D3D12 路径没有回归：同一构建下 `564 evaluations ran the network`，
`process #35: first frame the network answered: ran=1`。

---

## 2. 为什么原来 D3D11 不行

三处缺口，全部在层里（`deps/ofxr-v010/src/layer/openxr_layer.cpp`）：

| # | 缺口 | 原状态 |
|---|------|--------|
| 1 | `EyeProcessor` 只在 `create_d3d12_frame_generation_swapchains()` 里创建 | D3D11 的 `create_d3d11_frame_generation_swapchains()` 里没有 |
| 2 | `state->d3d12_images` 只在 D3D12 的 `enumerate_swapchain_images` 里填充 | D3D11 会话里永远是空表，释放路径拿不到可处理的纹理 |
| 3 | `D3D11D3D12SwapchainInterop` 只会把 D3D12 结果写回**层自己的私有 swapchain** | 没有「写回应用纹理」这个方向 |

网络本身从来不是问题：`nr_pe_bridge` 早就支持 D3D11（VaM 的 `openvr_api.dll` 走的就是它），
缺的是层里那一小段把 D3D11 纹理接到 D3D12 NR 上的接线。

---

## 3. 实现

### 3.1 `include/xrfg/d3d11_d3d12_interop.hpp`

- `initialize()` 的 private destination 参数改为可为空：纯 NR 的桥只需要 source。
- 新增（enum 尾部追加，ABI 不变）：
  - `D3D11InteropInitializationStage::create_transition_allocator = 26`
  - `D3D11InteropInitializationStage::create_transition_list = 27`
- 新增三个方法：
  - `begin_neural_source(index)` / `end_neural_source(index)`
    — 在**网络自己那条 D3D12 队列**上记录 COMMON→RENDER_TARGET / RENDER_TARGET→COMMON 的屏障对。
    只看队列顺序，不需要 fence，不需要 CPU 等待。
  - `publish_source(index)`
    — D3D12 队列 signal 共享 fence → D3D11 context 等同一 fence → `CopySubresourceRegion` 回应用纹理 → 再 signal。

### 3.2 `src/d3d11/d3d11_d3d12_interop.cpp`

- `validate_images(..., bool allow_empty)`：允许 destination 列表为空。
- `Impl` 新增 `transition_allocator` / `transition_list`（`initialize()` 里创建，`Close()` 后复用）。
- 实现上面三个方法（`record_source_transition` 是前两个的共同实现）。

### 3.3 `src/layer/openxr_layer.cpp`

- `SwapchainState` 新增 `nr_interop`（D3D11 专用的 NR 载体）。
- 新函数 `create_d3d11_neural_rendering(state, images, existing)`：
  - `existing` 非空（帧生成已建了 interop）→ 复用，不重复建共享纹理；
  - 否则建一个只有 source 的 `D3D11D3D12SwapchainInterop`；
  - 然后建 `EyeProcessor`（和 D3D12 路径同一套 `ensure()`），失败只记日志、不致命。
- D3D11 的 `enumerate_swapchain_images` 分支：帧生成之后（**无论帧生成是否成功**）尝试建 NR，
  `nr_probe.log` 打 `[probe] d3d11 swapchain: generation=%d nr=%d`。
- `layer_release_swapchain_image_impl` 重构：NR 抽成一个 lambda，两条路复用
  - 有历史/帧生成：`prepare_capture` 之后跑网络，答案交给合成器（原 D3D12 行为不变）；
  - 无历史（纯 D3D11 NR）：`prepare_capture` + `begin_neural_source` → 网络 → `end_neural_source` + `publish_source`。
- `destroy_neural_rendering(state)`：在销毁 swapchain / session / instance 时释放 NR 载体与 processor。
  **注意**：它和 `destroy_frame_generation_swapchains` 分开，后者在每次 enumerate 重建时也会调用，
  混在一起会把 NR 状态误清（这是实现过程中实际踩到的坑，见 §6）。
- 新增 `XRFG_NR_ONLY=1`：关掉帧生成、只跑 NR 并把结果直接写回应用纹理。
  没有它，D3D11 会话的处理结果只出现在合成器的私有 swapchain 里，外部无法测量。

---

## 4. 数据流

```
应用 D3D11 纹理 (XR swapchain image, SHARED_NTHANDLE)
    │  ① ID3D11DeviceContext::CopySubresourceRegion   (prepare_capture)
    ▼
共享 D3D12 纹理 (HEAP_FLAG_SHARED, SIMULTANEOUS_ACCESS)
    │  ② 队列屏障 COMMON -> RENDER_TARGET             (begin_neural_source)
    ▼
DLSSNR 网络（Vulkan，经 nr_pe_bridge 导入同一块显存）
    │  ③ 队列屏障 RENDER_TARGET -> COMMON             (end_neural_source)
    ▼
共享 D3D12 纹理（已增强）
    │  ④ D3D12 signal → D3D11 wait → CopySubresourceRegion (publish_source)
    ▼
应用 D3D11 纹理（下一帧继续被应用覆盖/呈现）
```

①②③④ 全部由队列/fence 排序，**渲染线程上没有任何 CPU 等待**。

---

## 5. 验证

### 5.1 环境

- GPU：AMD Radeon RX 9070 XT（RDNA4 / gfx1201）
- 运行时：MockXR（`scratch/mockxr/mockxr.json`，无头）
- 层：`C:\Users\35051\AppData\Local\OFXR Bridge\RuntimeLayer\v059\`
- 测试程序（均为本仓库 `scratch/mockxr/` 下自建）：
  - `xr_d3d11_test.exe` — D3D11 OpenXR 会话冒烟测试（`scratch/mockxr/xr_d3d11_test.cpp`）
  - `xr_d3d11_verify.exe` — 逐像素写回验证（`scratch/mockxr/xr_d3d11_verify.cpp`）
  - `xr_d3d12_test.exe` — 原有 D3D12 回归测试

### 5.2 结果

| 测试 | 命令 | 结果 |
|------|------|------|
| D3D11 冒烟 | `xr_d3d11_test.exe 500` | 500 帧无崩溃；`session: 972 evaluations ran the network` |
| D3D11 写回 | `XRFG_NR_ONLY=1 xr_d3d11_verify.exe 200` | 视口内 22 000+ 像素改变，外部 ~600（软边）；`382 evaluations ran the network`；`nr.log` 首次 `ran=1` |
| D3D12 回归 | `xr_d3d12_test.exe 300` | `570 evaluations ran the network`；`nr.log` 首次 `ran=1`，无退化 |
| 跨会话（新） | `xr_d3d11_two_sessions.exe 300` | 修复前第二会话 `ran=0`、`dll_calls` 冻结；修复后第二会话 `ran=1`、`dll_calls` 持续增长 |
| **VaM 实机** | `VaM-OpenVR-DLSSNR.bat` | **`asked 17672, ran 17495 (99.0 %)`，`passed through 177`（全是建网等待的首 1.7 s）；decline 只在启动建网期，之后 18 600+ 行无一例 |

写回测试逐帧统计（`xr_d3d11_verify.log`）：

```
frame 60: 186594 of 14688000 pixels changed (180720 inside the crop, 5874 outside)
frame 120: 30362 of 14688000 pixels changed (29490 inside the crop, 872 outside)
frame 218: 24308 of 14688000 pixels changed (23676 inside the crop, 632 outside)
frame 219: 23724 of 14688000 pixels changed (23118 inside the crop, 606 outside)
```

方框外的那几百个像素来自软边（`nr_fovea.txt` 第 8 行 320 px 的 feather band），符合设计。

---

## 6. 实现中踩到的坑

1. **`destroy_frame_generation_swapchains()` 不能顺手清 NR 状态。**
   它在每次 `enumerate_swapchain_images` 重建历史时都会被调用。第一版把 NR 清理放进去，
   结果 D3D12 路径的 `d3d12_images` 被清空，`nr.log` 立刻变成 `images=0`、网络一次都不跑。
   现在拆成独立的 `destroy_neural_rendering()`，只在销毁 swapchain/session/instance 时调用。

2. **`publish_source` 的 mip 参数。**
   `copy_mip_zero(dst, src, array_size, src_mips, dst_mips)`：写回时源是共享纹理（1 mip）、
   目标是应用纹理（可能多 mip），两个参数不能写反。

3. **网络的 `target_state` 必须是 RENDER_TARGET，而 D3D11 侧只允许 COMMON。**
   这就是 `begin/end_neural_source` 这对屏障存在的原因；缺了它 D3D11 会拒绝共享纹理。

4. **跨会话必须复用同一个 D3D12 队列（VaM 实机才暴露）。**
   OpenComposite 会先建一个探测用会话，拿到游戏真实纹理后再 `ShutdownSession()` 重建一个
   （`XrBackend::CheckOrInitCompositors`）。转发器的 `Session::Impl::own_queue` 绑定它见的第一个队列，
   而它的命令列表和完成 fence 都跟着这一个队列走——第二个会话换了队列，于是每一帧都
   `the frame is on another D3D12 queue than the network's`，对外只显示
   `model evaluate queue (D3D12): the queue-level hand-over declined`。
   现象是第二会话 `nr.log` 全是 `ran=0` 且 `dll_calls` 冻在某个值不再增长（转发器根本没被调用）。
   修法：`acquire_shared_d3d12_device_for_d3d11()` 按适配器 LUID 在进程内复用同一对 device/queue，
   会话销毁时只 Release 引用、不真正销毁。

5. **`OFXRBridgeTray.exe` 会覆盖 v059（部署坑，不是代码坑）。**
   托盘启动时把 `...\EasyUEVR-3dofAvowed\OFXR-v010-NR\ofxr\XR_APILAYER_XRFrameBridge_diagnostic.dll`
   复制到 `%LOCALAPPDATA%\OFXR Bridge\RuntimeLayer\v059\`。只改 v059、不改 tray 自带副本，
   托盘下次一起来就把新版打回旧版。实测踩过：18:38 部署 `D1B4F8F8`，19:41 VaM 跑的是它
   （`nr.log` 里有 `first frame the network answered`，该字符串只在 `D1B4F8F8` 里），
   19:49 托盘重启后 v059 变回 `914B9D96`，19:56 检查时看到的就是旧版。
   **部署必须两个位置一起写。**

---

## 7. 部署

### 7.1 用哪个文件

```
F:\AI\001\openxr-dlss5\deps\ofxr-v010\build\Release\XR_APILAYER_XRFrameBridge_diagnostic.dll
MD5 6BED16E65F2DA7CE940E64C00559E035（含跨会话队列复用修复）
```

替换这两个位置（tray 会在下次启动时把它装回 v059，两边一起换才不会被打回旧版）：

```
C:\Users\35051\AppData\Local\OFXR Bridge\RuntimeLayer\v059\XR_APILAYER_XRFrameBridge_diagnostic.dll
C:\Users\35051\Desktop\EasyUEVR-3dofAvowed\OFXR-v010-NR\ofxr\XR_APILAYER_XRFrameBridge_diagnostic.dll
```

旧 DLL 备份在 `XR_APILAYER_XRFrameBridge_diagnostic.dll.bak_pre_d3d11`
（MD5 `914B9D9681446A2841661F6BE0E340D2`，回滚用）。

`nvngx.dll_dlssnr.dll`（MD5 `25D347B46AE532D546826E83EF82C050`）**不用换**：
它已经带 `dlssnr_call_evaluate_queue`，本次改动没有动它。

**VaM 侧不动**：`VaM_Data\Plugins\openvr_api.dll` 保持纯 OpenComposite
（MD5 `7B600FA47323E89556F7D9901D148DC7`，无 VaM 内置 DLSSNR），NR 全部由 OFXR 层提供。

### 7.2 配置

- 普通使用：什么都不用配。D3D11 游戏启动即走「帧生成 + NR」；帧生成不可用的游戏仍然能拿到 NR。
- 只想验证/只要 NR：设 `XRFG_NR_ONLY=1`（关帧生成，NR 结果直接进应用纹理）。
- NR 开关：`PageUp`（运行时切换）；方框大小与软边：`nr_fovea.txt`。

### 7.3 回滚

把 `.bak_pre_d3d11` 改回原名即可。层与 DLL 都是纯本地文件，不涉及注册表以外的状态。

---

## 8. 没有做的事 / 已知边界

- **没有替换 VaM 的 `openvr_api.dll` 路线。** VaM 继续用纯 OpenComposite（`7B600FA4`，不含内置 DLSSNR），
  NR 全部由 OFXR 层提供，两者互不影响。
- **没有改上游 `tig3rmast3r/OFXR-Bridge`。** 上游的 NR 已换成 NVIDIA NGX，在 A 卡上不可用；
  本分支只基于 v0.1.0 的 `src/nr/` 继续长。
- **MockXR 与 VaM 实机都已验证。** 真实头显（VD / SteamVR）下的表现还需要一次带 HMD 的确认；
  层对 `nr_only` 之外的行为与 D3D12 路径共用，风险主要在共享纹理的格式覆盖面上
  （`shared_format` 表已覆盖常见 8/10/16-bit 颜色格式）。
- **`useXeSS=true` 未改动。** VaM 的 `opencomposite.ini` 保持原样；OpenComposite 的 XeSS 路径在
  DLSSNR 不可用时才会接管 eye 输出，两者不会同时写同一张纹理，但若要做纯净 A/B 对比可以临时关掉。
- **性能未测。** `publish_source` 每帧两次 `CopySubresourceRegion`（全分辨率），在 2700x2720 上应当可忽略，
  但没有做 A/B 帧时间对比。
