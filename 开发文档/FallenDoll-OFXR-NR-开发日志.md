# Fallen Doll 原生 OpenXR 走 OFXR 层 DLSSNR — 开发日志

> 日期：2026-12-01 21:29 – 2026-12-02 00:03 (Asia/Hong_Kong)
> GPU：AMD Radeon RX 9070 XT（RDNA4 / gfx1201）
> 头显运行时：Virtual Desktop VDXR 1.1.0（`virtualdesktop-openxr.json`）
> 游戏：Fallen Doll `K:\game\FD_v0.91_crack`（UE 5.7.4，**D3D12 RHI**，OpenXR 插件 + `XR_KHR_D3D12_enable`）
> 层：`XR_APILAYER_XRFrameBridge_diagnostic.dll` @ v059，分支 `d3d11-nr`
> 目标：让 FD 的**原生 OpenXR** 会话吃到 OFXR 层端的 DLSSNR

---

## 一、结论

**未完成。** 线路打通到「游戏能进 VR + 网络满速运行」，但**画面始终无 NR 效果**。

| 里程碑 | 状态 | 备注 |
|---|---|---|
| 层能被 FD 的 loader 拦截 | ✅ | 5× `xrNegotiateLoaderApiLayerInterface` |
| 游戏能进 VR | ✅ | 需要正确的启动路径（见三） |
| NR 网络建起来并持续运行 | ✅ | `process #293` 起 `ran=1`，跑到 `#21000`，`dll_calls=21000` |
| **画面出现 NR 效果** | ❌ | 按 `PageUp` 只有掉帧，画面无变化 |
| 稳定性 | ⚠️ | 最后一次实测崩溃（`EXCEPTION_ACCESS_VIOLATION`），原因未定位，见七 |

---

## 二、环境与链路

```
Paralogue-Win64-Shipping.exe
  │
  ├─ Engine\Binaries\ThirdParty\OpenXR\win64\openxr_loader.dll  (v1.0.25, 1,960,960 B)
  │     └─ 支持 ApiLayers\Implicit / Explicit / XR_API_LAYER_PATH / XR_ENABLE_API_LAYERS
  │        （ASCII 串直接内嵌，非 UTF-16）
  │
  ├─ VDXR 1.1.0  （HKCU ActiveRuntime = C:\Program Files\Virtual Desktop Streamer\OpenXR\virtualdesktop-openxr.json）
  │
  └─ OFXR 层（HKCU\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit）
        └─ xrEnumerateSwapchainImages / xrReleaseSwapchainImage 上挂 NR
```

**关键事实（早期误判纠正）**：层拦截**不是**问题。FD 自带的 loader 支持 API layer，层被正常加载并执行 hook。

---

## 三、启动路径（踩坑最深的一处）

FD 的 VR 启动不是直接带 `-vr`，而是**两步**（`VRAuto=1`）：

```
第 1 个进程：普通启动（桌面模式）
    ↓ 检测到头显
    ↓ 自己退出（日志 ~153 tick）
第 2 个进程：带 -RehostRestartWait=29940 重启   ← 这个才是真 VR 进程
```

对应日志证据（21:52 那次成功）：

```
13:52:16  父进程 LogExit: Exiting（153 tick，桌面模式）
13:52:19  子进程启动：... -RehostAskVR=0 -RehostRestartWait=29940
13:52:23  r.FidelityFX.FSR.Enabled = "1"
13:52:23  Resizing VR buffer to 4320 by 2176      ← 第二次 resize
13:52:24  VR render: AA 4, DLSS 1, screen percentage 80, both eyes 5400x2720, 29 fps
```

**手工拼 `-vr` 会跳过第 2 步**，游戏卡在第一次 `Resizing VR buffer to 5404x2720` 之后（表现为黑屏 60 秒后崩）。这条弯路导致很长一段时间误判为「层导致黑屏」。

### VR 失败回退机制

游戏在 VR 启动开始时写 `Saved\RehostVRStart.pending`；若下次启动时该文件仍存在，判定「上次 VR 没完成」，把 `VRMode` 改成 0 并强制桌面模式，日志：

```
VR-FALLBACK(last VR start did not finish: VRMode=0 saved)
```

**手动把 `VRMode` 改回 1 不够** —— 只要 pending 文件还在，下次仍会被打回。
仓库里提供了两个脚本：

- `K:\game\FD_v0.91_crack\vr-test-watch.bat` — 常驻监视，文件一出现就删（`--once` 单次）
- `K:\game\FD_v0.91_crack\vr-test.cmd` — 正式测试启动器：删 pending → 校验 `VRMode=1` + `VRAuto=1` → 按原版参数启动 → 运行期间持续删 pending

---

## 四、代码改动（分支 `d3d11-nr`，5 个提交）

| 提交 | 内容 |
|---|---|
| `a4eef95` | **D3D12 独立 NR 路径** `create_d3d12_neural_rendering()` |
| `5f7c6e5` | D3D12 默认 **NR-only**；修 `wait-before-acquire` 导致 `waited_count` 恒为 0 |
| `97f0a26` | 清理 `nr_probe_log` 里的锁内 lambda |
| `494ce8c` | NR 创建**推迟到第一帧 release**（原本在 `xrEnumerateSwapchainImages` 里同步建，卡死 UE5 VR 初始化） |
| `cd1c3f1` | release 前 **fence 等待**（未验证有效） |

### 4.1 D3D12 为什么原先没有 NR

改动前，D3D12 会话的 NR **只能作为帧生成的副产品**创建（`create_d3d12_frame_generation_swapchains()` 内部，L983-1002）。而 FD 建三个私有 swapchain 会卡死 VR 初始化（见五），因此必须先有独立的 NR 路径。

### 4.2 建网时机

`xrEnumerateSwapchainImages` 里同步建网（Vulkan 设备 + 网络编译，秒级）会让 UE5 的 VR 初始化永远走不到第二次 resize。改为**第一帧 `xrReleaseSwapchainImage` 时懒创建**。

### 4.3 帧生成的代价（实测）

在 FD 上开帧生成（`XRFG_NR_FG=1`）时：**41 fps**，80 秒内 `continuity_reset` 触发 **1964 次**（每帧一次），`app_wait_frame` 平均 **31.7 ms**，画面明显拖拽。原因是 FD 自带 `FSRSwapchainProvider` + Streamline PCL，与三个私有 swapchain 抢时序。故 D3D12 默认 `nr_only=true`。

---

## 五、NR 无效的排查过程

### 5.1 排查时间线

| 阶段 | 观察 | 结论 |
|---|---|---|
| 初始 | 3928 次 release 全部 `idx=-1` | `waited_count` 恒为 0（wait 早于 acquire），NR 一次没跑 → 已修 |
| 修后 | `idx=0`，`process #293` 起 `ran=1`，跑到 `#21000` | 网络确实在跑 |
| 画面 | 按 `PageUp` 仅掉帧，**画面零变化** | 写回没生效 |

### 5.2 已排除的假设

| 假设 | 验证方式 | 结果 |
|---|---|---|
| 格式 SRGB 不匹配 | 读 UEVR 源码 `D3D12Component.cpp:6994` | ❌ 排除：UEVR 也用 `DXGI_FORMAT_B8G8R8A8_UNORM_SRGB`（=91），与 FD 相同 |
| 边缘软化干扰 | `nr_fovea.txt` 第 8 行 `320→0` | ❌ 排除：`soften: off` 后画面仍无变化 |
| 纯色绘制测试 | `nr_debug.txt=1` | ⚠️ 该路径本身有 bug，导致载入崩溃，已回退为 0，不再使用 |
| GPU 同步缺失 | 见 5.3 | ⏳ 加了 fence，未取得有效验证（最后一次实测崩溃） |

### 5.3 UEVR 对照（源码核实）

UEVR 源码：`F:\AI\001\游戏1\uevr-src`（`origin: github.com/joeyhodge/UEVR`）

**UEVR 的 OpenXR swapchain 格式**（`src/mods/vr/D3D12Component.cpp:6994`）：

```cpp
standard_swapchain_create_info.format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
```

**UEVR 在 release 前等待 GPU**（`src/mods/vr/D3D12Component.cpp:7752-7766`）：

```cpp
if (texture_index < ctx.texture_contexts.size() && ctx.texture_contexts[texture_index] != nullptr) {
    ctx.texture_contexts[texture_index]->commands.wait(INFINITE);
}
auto result = xrReleaseSwapchainImage(swapchain.handle, &release_info);

if (result == XR_ERROR_RUNTIME_FAILURE) {
    for (auto& texture_ctx : ctx.texture_contexts) {
        if (texture_ctx != nullptr) texture_ctx->commands.wait(INFINITE);
    }
    result = xrReleaseSwapchainImage(swapchain.handle, &release_info);
}
```

**转发器只排队不等待**（`scratch\dlssnr-src-soften\windows\src\pe\nr_pe_session.cpp:4807-4820`）：

```cpp
ID3D12CommandList* one = list;
f.queue->ExecuteCommandLists(1, &one);
if (FAILED(f.queue->Signal(s.own_lists_fence, s.own_lists_value + 1))) { ... }
++s.own_lists_value;
...
return ran;   // "ran" 只表示命令已提交，不表示 GPU 已执行完
```

该设计对 ReShade / OptiScaler 成立（它们后续继续往同一队列提交，GPU 按序执行）；但层在 `process()` 之后立即 `xrReleaseSwapchainImage`，**队列后没有后续提交**，runtime 可能在 NR 写入前就把纹理取走。

### 5.4 已实施但未验证的修复（`cd1c3f1`）

在 `xrReleaseSwapchainImage` 之前加 fence：

```cpp
if (session->graphics_binding == d3d12 && nr_enabled) {
    if (has_processor) wait_for_d3d12_queue(session);   // Signal + SetEventOnCompletion + Wait
}
result = dispatch->release_swapchain_image(...);
```

- fence 每 session 建一次，复用
- **8 ms 超时**，超时跳过等待（画面回到无效果），不卡渲染线程
- session 销毁时 `CloseHandle`，避免重连泄漏
- MockXR 回归：D3D12 `936 evaluations` / D3D11 `570 evaluations` 均通过

---

## 六、崩溃记录（按时间）

| 时间 | 层 | 现象 | 异常码 / 关键日志 |
|---|---|---|---|
| 21:31 | 有（双注册） | 黑屏卡死 | 停在 `Resizing VR buffer to 5404x2720`，无 crash |
| 22:09 | 有（双注册） | NR 跑 125 帧后崩 | `EXCEPTION_STACK_OVERFLOW`，栈全是层 DLL |
| 22:18 | 有（单注册） | 零帧黑屏 | `generation=0 nr=1` 但 0 次 release |
| 22:21:59 | 层禁用 | 载入崩溃 | `FMallocBinned2 Attempt to realloc an unrecognized block / canary == 0xf3 != 0xe3` |
| 23:19 | 有 | 载入崩溃 | 无层日志（未到 ensure） |
| 23:46 | 有（含 fence） | 第二次 resize 后卡 37 秒崩溃 | `EXCEPTION_ACCESS_VIOLATION reading address 0xffffffffffffffff`，栈全在游戏本体 |

### 6.1 层重复注册 → 栈溢出（已修复）

`HKCU\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit` 下曾有**两个** manifest 指向同一 DLL：

```
XR_APILAYER_XRFrameBridge_manual-67585-64548237.json
XR_APILAYER_XRFrameBridge_manual-6580-13297531.json
```

loader 逐 manifest 加载 → 同一 DLL 加载两份 → 层内 `xrEndFrame` 调 `state->dispatch->end_frame()` 时 `dispatch` 指向另一个本层实例 → A 调 B、B 调 A → 栈溢出：

```
Unhandled Exception: EXCEPTION_STACK_OVERFLOW
[Callstack] 0x...a2be3e2d XR_APILAYER_XRFrameBridge_diagnostic.dll!UnknownFunction
[Callstack] 0x...a2bf41d4 XR_APILAYER_XRFrameBridge_diagnostic.dll!UnknownFunction
[Callstack] 0x...a2bf44e1 XR_APILAYER_XRFrameBridge_diagnostic.dll!UnknownFunction
           （三个地址循环，间距 < 1KB = 同一调用环）
```

托盘 `OFXRBridgeTray.exe` 会自行创建 manifest。修复：停托盘，清空全部 `manual*.json` 与注册项，只重建一个。
防呆脚本：`F:\AI\001\openxr-dlss5\scratch\check_layer_registration.ps1`（>1 个即报红）。

### 6.2 未解决：23:46 崩溃

- 层日志只有 4 次 `enumerate` + 2 次 `d3d12 swapchain: generation=0 nr=0`，**无 `nr.log`**
- 游戏侧：第二次 `Resizing VR buffer to 4320 by 2176` **已成功**（1471 行 `Load map complete /Game/VRContent/Map/Title/VR_Title`），随后卡 37 秒
- 崩溃栈全部落在 `Paralogue-Win64-Shipping.exe`，**无层 DLL 地址**
- 崩溃点在**首次 `release` 之前**，即 fence 代码尚未执行

**未定位。** 下一步应做 A/B：回退 `cd1c3f1`（fence 版本）跑一次，确认崩溃是否由该提交引入。

---

## 七、当前部署状态

```
层注册：HKCU\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit
        1 个 entry → v059\XR_APILAYER_XRFrameBridge_manual-34492-45039140.json（值 0）

DLL：C:\Users\35051\AppData\Local\OFXR Bridge\RuntimeLayer\v059\
       XR_APILAYER_XRFrameBridge_diagnostic.dll   921870E7DB7C6342258C6AC8F0612D46  596,480 B
     C:\Users\35051\Desktop\EasyUEVR-3dofAvowed\OFXR-v010-NR\ofxr\
       XR_APILAYER_XRFrameBridge_diagnostic.dll   921870E7DB7C6342258C6AC8F0612D46  596,480 B

配置：nr_fovea.txt = 1600 / 0 / 200 / 0 / 0 / 90 / 0 / 0   （soften 关闭）
      nr_debug.txt = 0
```

> ⚠️ 当前部署的是**含未验证 fence 修改**的 `cd1c3f1`。若要回到「能进 VR、NR 跑但无效」的已知状态，回退 `494ce8c`。

---

## 八、下一步建议

1. **先处理稳定性**：`cd1c3f1` 回退与否的 A/B，确认 23:46 崩溃来源
2. **验证 fence 假设**：若回退后能稳定进 VR，再单独上 fence 版，看画面是否出现 NR 效果
3. **若 fence 仍无效**，往转发器内部查：`run_after()` 写的是 `f.target` 还是 twin 纹理，`target_subrect` 是否被正确使用
4. **纯色调试路径**（`nr_debug.txt`）需先修好再用 —— 当前实现会在 `fmt=91`（SRGB）下崩溃

---

## 九、相关文件

| 路径 | 说明 |
|---|---|
| `deps\ofxr-v010\src\layer\openxr_layer.cpp` | 层主体（NR 创建、release 路径、fence） |
| `deps\ofxr-v010\src\nr\eye_processor.cpp` | EyeProcessor：`process()`、裁剪坐标、debug 绘制 |
| `scratch\dlssnr-src-soften\windows\src\pe\nr_pe_session.cpp` | 转发器：`run_d3d12_queue()`、twin 管理 |
| `scratch\dlssnr-src-soften\windows\src\pe\nr_dlssnr_model.cpp` | `evaluate_d3d12_queue()` |
| `K:\game\FD_v0.91_crack\vr-test.cmd` | 测试启动器（含 pending 清理与前置校验） |
| `K:\game\FD_v0.91_crack\vr-test-watch.bat` | pending 文件监视/删除 |
| `scratch\check_layer_registration.ps1` | 层重复注册检查 |
| `F:\AI\001\游戏1\uevr-src` | UEVR 源码（对照参考） |

---

## 十、经验教训

1. **先确认启动路径，再怀疑代码。** 「黑屏」有很长一段时间被归因于层，实际是手工 `-vr` 跳过了游戏自己的桌面→VR 重启握手。
2. **游戏自带的失败回退会掩盖问题。** `RehostVRStart.pending` 导致每次崩溃后下一次强制桌面，必须持续删除，否则「修好了」和「没修好」看起来一样。
3. **层重复注册是隐蔽的致命问题。** 同一 DLL 加载两份会产生 A→B→A 的调用环，表现为栈溢出且栈帧全在层内，容易被误判为层自身递归。
4. **日志时间戳要核对。** `nr_probe.log` 是 append 模式，多次运行混在一个文件里，必须按行号分段看，否则会把历史数据当成本次结果。
5. **`ran=1` 不等于画面生效。** 它只表示命令已提交到队列，GPU 是否执行、结果是否被显示，是完全不同的问题。
