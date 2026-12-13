# OFXR-Bridge × DLSSNR（AMD 神经网络渲染）开发文档

> 适用版本：v4-subrect（`8F0C3FE1`）
> 状态：**可用**。DLSS 正常工作，1600 矩形固定注视点，硬边界。
> 记录范围：v1 → v4 的完整演进，以及 v5 → v8 的失败尝试（供后续参考，避免重走）

---

## 一、背景与目标

| 项 | 说明 |
|---|---|
| 游戏 | Fallen Doll（`K:\game\FD_v0.91_crack`），UE5 + D3D12 |
| GPU | AMD Radeon RX 9070 XT（RDNA4，gfx1201） |
| 显示 | Quest 3（4128×2208） |
| 桥接 | OFXR-Bridge v0.1.0（OpenXR 隐式 API 层），装在 `...\OFXR Bridge\RuntimeLayer\v059\` |
| 目标 | 在 VR 里跑 DLSS 5 神经网络渲染（DLSSNR-AMD），并做固定注视点 |

### 关键前提：为什么不用官方 DLSS 路线

DLSS 是 NVIDIA 专有。A 卡上游戏的 `nvngx_dlss.dll` 无法运行，
所以**不能**走「游戏调 DLSS → OFXR 拦截 → 插入 NR」这条路。

本方案用 **DLSSNR-AMD 自己的 forwarder**（`nvngx.dll_dlssnr.dll`），
它把神经网络跑在独立的 Vulkan 设备上（RDNA4 原生），与游戏的 D3D12 并行。

---

## 二、架构

```
OpenXR 层（XR_APILAYER_XRFrameBridge_diagnostic.dll，本地编译）
    │
    ├─ xrEndFrame：缓存每眼的 image_rect + fov（D3D12ReprojectionView）
    │
    └─ xrReleaseSwapchainImage：每眼调用 EyeProcessor::process(region)
            │
            ├─ 算固定注视点的裁剪矩形（光学中心 + 偏移）
            ├─ nr::Runtime::evaluate(...)  ──→ nvngx.dll_dlssnr.dll
            │                                      └─ dlssnr_call_evaluate_queue
            │                                            （queue 级交接，DLL 自己建列表）
            └─ 可选：羽化合成（当前关闭）

forwarder（nvngx.dll_dlssnr.dll，远程 MinGW 交叉编译）
    └─ Session::run_d3d12_queue
          ├─ 把 swapchain 的子矩形 twinning 到内部纹理
          ├─ 跑 DLSSNR 网络（Vulkan / ACO）
          └─ 结果拷回同一子矩形
```

### 为什么用「queue 级交接」

OpenXR 层**永远看不到游戏的命令列表**。所以早期用「自己的 list 录制」的路径全部失败：
DLL 录的命令没人提交。

`run_d3d12_queue` 是唯一可行路径：宿主只给 device + queue + 纹理，
DLL 内部建列表、录制、提交、Signal。

---

## 三、版本演进（v1 → v4）

### v1-initial — `A8035DDE` — 9,968 KB

**第一个能跑的版本。** DLL 能加载、特征能创建，但每次 evaluate 都失败。

```
[nr] model evaluate queue (D3D12): ACO Mode is off for this run: needs ACO Mode
```

**问题**：DLSSNR 的 forwarder `DllMain` 里没有调用 `configure_network()`，
所以 ACO（AMD 的着色器编译后端）没有初始化。

---

### v2-aco — `2AE972DD` — 9,969 KB

**修复**：在 `DllMain` 里 `set_module` 之后调用 `configure_network()`。

之后网络能建起来，但 evaluate 仍然失败：

```
[nr] bridge: a recorded frame was not run
```

**问题**：DLL 在**宿主给的命令列表**上录制，但那个列表没有任何队列提交。
OpenXR 层没有可用的列表，传进去的是自己的。

---

### v3-queue — `98409C87` — 9,970 KB

**修复**：新增导出 `dlssnr_call_evaluate_queue`，走 `Session::run_d3d12_queue`。
宿主只给 device/queue/纹理，DLL 内部建列表、录制、提交、Signal。

**这是架构性的转折点**，此后的所有版本都基于它。

之后网络能跑（`-> ran`），但画面是**两只眼混在一起**：

```
[nr] bridge: twin 5400x2720        ← 整个双宽纹理被当成一只眼
```

**问题**：FD 提交 5400×2720 双宽纹理（左眼 0..2700，右眼 2700..5400）。
DLL 把整张当一只眼，网络看到两张脸。

---

### v4-subrect — `8F0C3FE1` — 9,971 KB ← **当前版本**

**修复**：`D3D12QueueFrame` 加 `target_subrect`，`D3D12Frame` 的 twinning 只覆盖该子矩形。

```cpp
// nr_pe_session.hpp
Subrect target_subrect{};   // x/y/width/height，0 表示整个资源
```

**行为**：
- twin 建为裁剪区大小（1600×1600）
- `CopyTextureRegion` 从子矩形拷入
- 网络在 1600×1600 上跑
- 结果 `CopyTextureRegion` 回同一子矩形

**验证日志**：
```
[nr] ensure: fovea crop=1600 -> network 1600x1600
[nr] process #1: res=... eye=2700x2720+0+0 fmt=91 state=4
[nr] process #1: ran=1 1600x1600 at 877,722
[nr] bridge: twin 1600x1600
dlssnr-amd.log: -> ran 2958 次
```

**已知问题**（v4 时代；v10-soften 已解决接缝）：
- ~~裁剪区边界有可见的**明暗接缝**~~ → **v10-soften 已修**（方案 A 边缘软化，实机验收通过）
- 画面**偏灰** —— 不是缺陷，是 DLSS5 模型本身的特性（2026-12-01 确认）

---

## 四、固定注视点的裁剪算法

### 为什么不能简单取几何中心

FD 提交的每眼投影是**不对称**的：

```
eye0: L=-0.8798  R=+0.6353  U=+0.6776  D=-0.8720
eye1: L=-0.6353  R=+0.8798（镜像）
```

用 tan 值换算的**光学中心**（画面里真正正对前方的点）不是几何中心：

```cpp
tx = (0 - tan(angle_left)) / (tan(angle_right) - tan(angle_left));
ty = (0 - tan(angle_up))   / (tan(angle_down)  - tan(angle_up));
```

实测 `tx ≈ 0.6212`（x ≈ 1677），`ty ≈ 0.5966`（y ≈ 1623），
**与几何中心差 327 像素**。用几何中心会让清晰区明显偏左。

### 最终位置

```
左眼 (877, 722)，右眼 (2922, 722)
```

`722` 是因为在光学中心基础上又上移了 100 像素（`crop_rise`）。

### 配置

`nr_fovea.txt`（放在 DLL 同目录）：

```
1600     裁剪边长
0        水平外推（crop_spread，0 = 无外推）
100      垂直上移像素（crop_rise，正 = 向上）
0        羽化宽度（0 = 关闭）
0        spatial work（0 = 关闭）
90       spatial centre
0        外围亮度百分比（0 = 关闭）
```

**改完重启游戏生效，不用重新编译。**

---

## 五、构建

### 宿主层（本地）

```powershell
$cmake = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
& $cmake -S F:\AI\001\openxr-dlss5\deps\ofxr-v010 -B build -G "Visual Studio 17 2022" -A x64 `
    -DXRFG_BUILD_LAYER=ON -DXRFG_BUILD_TESTS=OFF -DXRFG_BUILD_STANDALONE=ON
& $cmake --build build --config Release --target XR_APILAYER_XRFrameBridge_diagnostic
```

产物：`build\Release\XR_APILAYER_XRFrameBridge_diagnostic.dll`

### forwarder（远程，MinGW 交叉编译）

主机 `zhaochiqi@192.168.1.222`（Ubuntu 24.04.5）。
源码包与指令见 `F:\AI\001\游戏1\ofxr-build\`。
脚本：`windows/build/build_optiscaler_nr.sh`

产物：`nvngx.dll_dlssnr.dll`

### 部署（只有 v059 是运行时目录）

```
C:\Users\35051\AppData\Local\OFXR Bridge\RuntimeLayer\v059\    ← 运行时，游戏读这里
C:\Users\35051\Desktop\EasyUEVR-3dofAvowed\OFXR-v010-NR\ofxr\  ← 安装源/备份
C:\Users\35051\Desktop\EasyUEVR-3dofAvowed\ofxr1\ofxr\         ← 安装源/备份
```

**只有 v059 是运行时目录，日常改配置只改它。**

> **2026-12-01 实测更正**：旧说法「托盘 Arm 会从后两处重新拷贝到 v059，只改 v059 会被覆盖」
> **是错的**。托盘只操作 `tray.ini` / `ofxr_bridge.ini` / 层 DLL / json 清单，不碰
> `nr_fovea.txt` 和 `dlssnr-amd.ini`。实测托盘 Arm 后这些文件的时间戳都没变。
>
> 所有配置都由 DLL 按**自身所在目录**定位（`GetModuleHandleExW(FROM_ADDRESS)`），
> 而 OpenXR 层注册表指向 v059，所以层从 v059 加载 → 配置全从 v059 读。
>
> **唯一例外**：重装托盘时安装脚本会从源目录复制到 v059，重装前要把源目录配置也改好。

---

## 六、日志速查

| 文件 | 位置 | 内容 |
|---|---|---|
| `nr.log` | v059 | `EyeProcessor` 的每帧记录（crop、ran、耗时） |
| `dlssnr-amd.log` | v059 | forwarder 自己的日志（网络构建、每次 evaluate） |
| `nr_probe.log` | v059 | 层的探针日志（eye rect、fov、开关切换） |

**正常工作的特征**：

```
nr.log:
  [nr] ensure: fovea crop=1600 -> network 1600x1600
  [nr] process #N: ran=1 1600x1600 at 877,722

dlssnr-amd.log:
  [nr] bridge: twin 1600x1600, DXGI format 90 -> 87, VkFormat 44
  [nr] model evaluate queue (D3D12): feature #1, 1600x1600 -> ran
  [nr] session: N evaluations ran the network, 0 passed the frame through
```

---

## 七、热键

在层里轮询（`GetAsyncKeyState`，上升沿），每帧检查一次：

| 键 | 作用 | 日志 |
|---|---|---|
| **PageUp** | 开关 DLSS 神经渲染 | `[switch] neural rendering ON/OFF` |
| **PageDown** | 开关帧生成 | `[switch] frame generation ON/OFF` |

两个开关都默认开启。只在 `xrEndFrame` 的锁内轮询，避免跨线程竞争。

---

## 八、未解决的问题

### 1. 裁剪区边界有明暗接缝（主要问题）

**现象**：DLSS 输出区域的亮度/对比度与原图不同，边界是一条清晰的直线（竖边或横边）。

**这不是渐变能解决的**——DLSS 改变的是明暗关系，任何线性混合都会造出第三种颜色，
反而形成色带。**正确的解法是像素消融（dither）**：每个像素非此即彼，不产生中间色。

**尝试过的方案与失败原因**（详见第九节）：

| 方案 | 失败原因 |
|---|---|
| DLL 的 `ControlMask` | 缺 `mask_pre_fp32.spv` / `runtime_control_mask.spv`，源码和资源包里都没有 |
| 宿主侧 compute 合成 | `B8G8R8A8` 不支持 UAV → 设备移除 |
| 宿主侧 PS 合成（RTV） | 与 DLL 共用队列 → fence 卡死，槽位耗尽后全部跳过 |
| DLL 的 `SpatialCompression` | 见下 |

### 2. 画面偏灰 —— 不是问题，是 DLSS5 的特性

**结论（2026-12-01 用户确认）：偏灰是 DLSS5 模型本身的特性，不是缺陷，不要当 bug 修。**

~~下面对 `NR_DIRECT_IN` 的怀疑作废~~，保留仅作历史记录：

- ~~`colour_encoded` 是死字段~~（这条判断本身没错：全项目只有赋值，无读取）
- ~~v4 走 `Transfer::Encoded` 路径~~、~~v7 走 `Fmt::kHalf`~~ —— 格式链差异不是画质问题的原因

> ⛔ **不要再去验 `NR_DIRECT_IN=0`**。这条线已关闭。

### 3. `SpatialCompression` 未成功

见第九节 v5–v8。

---

## 九、失败的尝试（v5–v8）——避免重走

### v5-feather1 — `31E62C3B`

**目标**：用 DLL 的 `ControlMask` 做羽化。

**失败**：`Session::set_feather_mask()` 全项目没有调用点，`feather_side` 永远是 0，
运行时没分配遮罩，`record_all` 收不到 mask。

### v6-feather2 — `CB28F389`

**目标**：改成从 mask 纹理自身推导尺寸。

**失败**：崩溃。根因是**宿主侧层 DLL 没跟着部署**（v5 的 DLL 配 v4 的层），
队列级入口的参数数量不匹配。

### v7-spatial — `1952E6CF`

**目标**：启用 DLSSNR 原生的 `SpatialCompression`（外围压缩）。

**进展**：
- 新增导出 `dlssnr_call_set_spatial`
- `spatial_layout: ACTIVE`，`images in 1620x1632`（压缩生效）

**失败**：
```
[nr] wilsjo2 (ReShade route): the network: invalid NR colour frame
```
根因：`spatial_settings` / `spatial_frame` 是 `else if` 块内局部变量，
`run_after` 用的是悬空指针；且分支条件 `f.motion != nullptr` 永远为假。

### v8-spatial2 — `2BB906AC`

**修复**：把变量移到函数作用域，去掉 `motion` 条件。

**结果**：`spatial_layout: ACTIVE` 稳定出现，但**仍报 `invalid NR colour frame`**，
DLSS 完全不工作（`ran=0`）。

**最后一处未验证的修复**：`dlssnr-src-spatial3.zip`
——在 `SessionW2Io::network` 里给「无 depth」的情况补一个 `else if`，
把 packed motion（`sp_motion`）传给网络。若要走这条路，先编译这个包装上试。

---

## 十、重要约束与坑

### `ControlMask` 不可用

```cpp
// nr_runtime.cpp
if (mask_config.width) {
    k.create(s.ctx, (adapters/"mask_pre_fp32.spv").string(), ...);      // ← 文件不存在
    impl_->mask_resolve.create(s.ctx, (adapters/"runtime_control_mask.spv").string(), ...);
}
```

这两个 SPIR-V **源码里没有 GLSL/HLSL 源，构建脚本也不生成**。
它们是上游某个版本的预编译产物，这个源码树里完全缺失。

### `SpatialCompression` 的参数约束

```cpp
// nr_wilsjo2.hpp, axis_valid()
if (!(c > 0.0f) || w < 25.0f || w > 100.0f || !(c < w)) return false;
```

**`centre` 必须严格小于 `work`**。

- `work` = 压缩后的总宽度（占原图 %）
- `centre` = 中心保持 1:1 密度的范围（占原图 %）

`centre=90, work=60` 是非法组合，`spatial_layout` 直接返回 off。

### `SpatialCompression` 需要 motion

```cpp
const bool spatial = layout.active && (s.frame_reuse || !failed) && guides;
```

`guides = resources.motion != nullptr`。宿主不传 motion 就不启用。

DLL 内部有 `Impl::neutral_motion()` 可以生成一张清零的 `R16G16_SFLOAT` 场
（RenoDX 的 neutral guides 语义），但要走通还需要上面 v8 的修复。

### 宿主层不能往 DLL 的队列里提交工作

DLL 的 `run_d3d12_queue` 在它自己的队列上 `ExecuteCommandLists` + `Signal`。
宿主若往同一队列提交并等自己的 fence，**DLL 一旦每帧工作，宿主的 fence 永远不推进**，
槽位耗尽后全部跳过。

### 用 PowerShell 按行号改源码会损坏文件

本项目中多次发生（删除文件头、重复行、丢语句）。
**改用 Python 脚本按行索引修改**，或者用 `edit` 工具做精确字符串替换。
注意文件是 **CRLF**，`Replace` 的字符串里换行符不匹配会导致静默失败。

---

## 十一、版本对照表

| 版本 | MD5 | 大小 | 状态 |
|---|---|---|---|
| v1-initial | `A8035DDE` | 10,207,387 | ACO 未初始化 |
| v2-aco | `2AE972DD` | 10,208,368 | 录制无队列 |
| v3-queue | `98409C87` | 10,209,604 | 双宽当单眼 |
| **v4-subrect** | **`8F0C3FE1`** | **10,210,632** | **✅ 可用** |
| v5-feather1 | `31E62C3B` | 10,212,115 | 羽化未接线 |
| v6-feather2 | `CB28F389` | 10,212,627 | 崩溃（层未同步） |
| v7-spatial | `1952E6CF` | 10,214,711 | spatial ACTIVE，网络拒绝 |
| v8-spatial2 | `2BB906AC` | 10,216,069 | spatial ACTIVE，网络失败 |
| **v10-soften** | **`0E4E6600`** | **10,225,708** | **✅ 当前部署**：方案 A 边缘软化，层不变 |

备份位置：`build\_versions\<版本名>\`（只含 nvngx 及伴随 DLL，**不含层 DLL**）

---

## 十二、下一步建议

### ~~如果要修「发灰」~~ —— 已确认不是问题

**偏灰是 DLSS5 模型本身的特性**（用户 2026-12-01 确认）。`NR_DIRECT_IN` 那条线已关闭，
不要再去验 `-DNR_DIRECT_IN=0`。

### 如果要继续做 spatial

编译 `dlssnr-src-spatial3.zip`（补 packed motion 传递），
在 v8 基础上验证 `invalid NR colour frame` 是否消失。

### ~~如果要修边界接缝~~ —— 已完成

**v10-soften 已实装方案 A（边缘软化）并通过实机验收**，见 `build\边缘软化构建报告.md`。
在 forwarder 内部做 `lerp(原图, DLSS, smoothstep(d/band))`，`d=0` 处严格等于原图，带宽 320px。

若将来还想更进一步，剩下的备选是**像素消融（dither）**：4×4 Bayer 矩阵，
`mask[i] = (bayer[i]/16 < w) ? 1 : 0`，两个互补掩码保证每个像素必取其一。
同样必须做在 DLL 的命令列表里。
