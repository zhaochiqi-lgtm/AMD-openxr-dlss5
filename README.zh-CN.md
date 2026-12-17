# OFXR-DLSSNR-AMD v11

[English](README.md)

> **📦 运行时本体（可直接玩的那份）不在本仓库，请到 [Releases](../../releases) 下载。**
> 本仓库只放 **源码 + 开发文档 + 许可 + 校验和**。三个 `.bin` 模型文件合计约 580 MB、超过 GitHub 单文件 100 MB 限制，因此与运行时一起打成 zip 放在 Release 附件里。
>
> | 你要的东西 | 去哪拿 |
> |---|---|
> | 想直接用 → 解压即玩 | Releases → `OFXR-DLSSNR-AMD-v11-runtime.zip` |
> | 想改代码 | 本仓库 `src\layer-ofxr-v010`（OpenXR 层）+ `src\forwarder-dlssnr`（DLSS5 NR forwarder） |
> | 想看怎么实现的 | 本仓库 `开发文档\` |
> | 想核对下载完整性 | 本仓库 `SHA256SUMS.txt` 与 Release 页面的 sha256 |

---

**在 AMD 显卡上，给 OpenXR VR 游戏启用 DLSS5 神经网络渲染（Neural Rendering, NR）+ 固定注视点裁剪。**

这是一个 **OpenXR API 层**方案：不改游戏文件、不换 OpenXR 运行时、不注入进程。层挂在 OpenXR 上，在每一帧把眼睛图像里的一块中心区域交给一个跑在独立 Vulkan 设备上的 DLSS5 网络做超分/重建，再把结果写回眼睛纹理。因为只处理注视点中心一块，开销可控、四周仍是原始画面。

---

## 一、这是什么 / 与上游 OFXR-Bridge 的区别

本项目由两部分组成，**各自的上游不同**：

- **OpenXR 层**（`XR_APILAYER_XRFrameBridge_diagnostic.dll`）：基于 [OFXR-Bridge](https://github.com/tig3rmast3r/OFXR-Bridge)（LGPL-3.0-or-later，作者 tig3rmast3r）二次开发。上游原为**光流插帧**层，本版本改造成**神经网络渲染（NR）层**。
- **DLSS5 NR forwarder**（`nvngx.dll_dlssnr.dll`）：基于 **[DLSSNR-AMD](https://gitlab.com/mochizuki0323/DLSSNR-AMD)**（作者 mochizuki0323，**MIT**）——把 NVIDIA DLSS5 的 NR 网络重实现为 Vulkan compute shader、在 AMD RDNA4 上运行的开源项目。本版本把它封装成 OFXR 层加载的 `nvngx.dll_dlssnr.dll`（v10-soften：加了边缘软化，解决注视点区域的边界接缝）。该 forwarder 内含 [RenoDX-DLSS5-Generic](https://github.com/PEQHUB/RenoDX-DLSS5-Generic)（MIT）的色彩合成与 Passes 着色器。

| 组件 | 上游来源 | 本版本 (v11) |
|---|---|---|
| 层 `XR_APILAYER_XRFrameBridge_diagnostic.dll` | OFXR-Bridge（LGPL-3.0） | **D3D11/D3D12 神经网络渲染 + 固定注视点裁剪**（`d3d11-nr` 分支，606,720 B，MD5 `54F157B67EFDF32686E044A0E99D841E`） |
| 后端 `nvngx.dll_dlssnr.dll` | **DLSSNR-AMD**（MIT） | **DLSS5 NR forwarder（AMD / Vulkan）**，v10-soften，10,225,708 B，MD5 `25D347B46AE532D546826E83EF82C050` |
| 模型资源 | NVIDIA（专有，见附录） | 3 个神经网络模型（约 580 MB，见附录与 `LICENSE-与许可声明.md`） |
| 托盘 `OFXRBridgeTray.exe` | OFXR-Bridge 官方 v0.3.3 | 第三方改版 **v0.1.0 (V059)**，负责把本包 `ofxr\` 部署到运行时目录并注册 OpenXR 层 |

> ⚠️ **本版本只做 NR（神经网络渲染），不做插帧（Frame Generation）。** 若要插帧，请用上游 OFXR-Bridge 官方版。
> 名字里的 `dlssnr` = DLSS Neural Rendering，不是 DLSS 帧生成。

---

## 二、系统要求

- **GPU：AMD Radeon RX 9000 系列（RDNA4 / gfx1201）**，已在 **RX 9070 XT** 上实测。其他 AMD 卡可能可行但未验证；NVIDIA 卡不适用本 forwarder（请用上游 OFXR-Bridge 的 NVIDIA 后端）。
- **系统：** Windows 10 / 11 x64。
- **运行库：** Microsoft Visual C++ 2015–2022 Redistributable (x64)。
- **头显 / 运行时：** 任意 OpenXR 头显与运行时（Virtual Desktop VDXR、Quest Link、SteamVR 的 OpenXR 等均可；本包在 VDXR 上验证最多）。
- **游戏：** 走 OpenXR 的 VR 游戏。已验证的是 **D3D11 引擎游戏（VaM）**；D3D12 / UEVR 路径见第六节「验证状态」。
- **磁盘：** 完整解压约 540 MB（运行时）/ 36 MB（源码）。

---

## 三、包内结构

```
发布\
├─ README.md                     ← 本文件
├─ 安装说明.md                    ← 一步一步的安装/卸载
├─ CHANGELOG.md                  ← 版本记录
├─ LICENSE-与许可声明.md          ← 许可与第三方组件声明
├─ SHA256SUMS.txt                ← 全部文件校验和
│
├─ OFXR-DLSSNR-AMD-v11-runtime\  ← 运行时本体 + 全部依赖（解压即用）
│   └─ OFXR-Bridge\
│       ├─ OFXRBridgeTray.exe            ← 托盘程序（双击运行）
│       ├─ README.md / LICENSE / THIRD_PARTY.md / LICENSES\   ← 上游文档与许可
│       └─ ofxr\                         ← 会被托盘部署到运行时目录的全部内容
│           ├─ XR_APILAYER_XRFrameBridge_diagnostic.dll   ← OpenXR 层（NR + 裁剪）
│           ├─ nvngx.dll_dlssnr.dll      ← DLSS5 NR forwarder（AMD）
│           ├─ nvngx_dlssnr.dll          ← 同上副本（层按此名加载）
│           ├─ nr_fovea.txt              ← 裁剪区域配置（纯数字，8 行）
│           ├─ nr_fovea_说明.txt          ← 上面这个文件怎么改（中文）
│           ├─ nr_layers.ini             ← 多层 NR 参数
│           ├─ nr_debug.txt              ← 调试/涂色开关
│           ├─ dlssnr-amd.ini            ← forwarder 配置（网络、日志等）
│           └─ dlssnr-amd\               ← 模型与着色器资源（约 490 MB）
│               ├─ CC_SMALL_FP8_OPTIMIZED.bin   ← 默认网络（快）
│               ├─ CC_SILVER_AARDWOLD.bin       ← 高质量网络
│               ├─ CC_SMALL_FP8.bin             ← 备用网络
│               ├─ aco\  CC_SMALL_FP8_OPTIMIZED\  shaders\
│               └─ dlssnr-amd.default.ini
│
├─ OFXR-DLSSNR-AMD-v11-source\   ← 完整源码（可自行编译/审计/改）
│   ├─ layer-ofxr-v010\          ← OpenXR 层源码（分支 d3d11-nr）
│   ├─ forwarder-dlssnr\         ← DLSS5 NR forwarder 源码
│   │   ├─ windows\              ← 源码 + 构建脚本
│   │   └─ toolchain\Vulkan-Headers\   ← 构建所需 Vulkan 头文件
│   └─ patches\optional-reason-log.patch   ← 可选诊断补丁
│
└─ 开发文档\                      ← 设计稿、实现/验证报告、构建报告
    ├─ REPO.md  ARTIFACTS.md  转交文档.md  开发文档-DLSSNR-AMD.md
    ├─ D3D11-NR-实现与验证报告.md
    ├─ VaM-OFXR-NR-实机收尾日志.md
    ├─ FallenDoll-OFXR-NR-开发日志.md
    ├─ 设计稿\        （方案A边缘软化、方案B菱形旋转、理论验证、无头显测试环境）
    └─ 构建报告\      （25 篇逐轮构建/排查记录）
```

**快速上手只需要 `OFXR-DLSSNR-AMD-v11-runtime\`**。源码与文档是给想二次开发/审计的人看的。

---

## 四、快速开始（TL;DR）

1. 把 `OFXR-DLSSNR-AMD-v11-runtime\OFXR-Bridge\` 整个文件夹解压到一个**可写**目录（例如 `C:\OFXR`）。
2. 双击 `OFXRBridgeTray.exe` → 右下角托盘出现图标。
3. 托盘右键 → **Arm bridge until manual disarm**（武装）。托盘会把 `ofxr\` 全部内容部署到 `%LOCALAPPDATA%\OFXR Bridge\RuntimeLayer\<版本>\` 并注册 OpenXR 隐式层。
4. **正常启动游戏**（不要用管理员权限，除非托盘也用管理员运行——见第七节）。
5. 进 VR 后，看 `%LOCALAPPDATA%\OFXR Bridge\RuntimeLayer\<版本>\nr.log` 是否出现 `[nr] process #...: ran=1 ...` —— 出现即 NR 生效。
6. 游戏里 **PageUp** 开/关 NR（默认开）、**PageDown** 开/关帧生成、**Ctrl+F11** 循环切换网络模型。详见第五节的「游戏内快捷键」表。

详细步骤、配置、卸载见 **`安装说明.md`**。

---

## 五、配置速查

| 想改什么 | 改哪个文件 | 说明 |
|---|---|---|
| 裁剪区域大小/上下位置 | `nr_fovea.txt` | **只能放纯数字，一行一个，共 8 行**。第 1 行=裁剪边长（默认 1600），第 3 行=上下偏移（默认 200）。改错会掉帧。详见 `nr_fovea_说明.txt` |
| 换网络 / 日志 / 其它 | `dlssnr-amd.ini` | `[Network] Model` 默认 `CC_SMALL_FP8_OPTIMIZED` |
| 多层叠加 | `nr_layers.ini` | `[Layers] Count = 1`（1–4），每层独立参数 |
| 调试涂色 | `nr_debug.txt` | `0`=关；`1..7` 涂不同区域 |

> ⚠️ `nr_fovea.txt` 里**绝对不能加注释或空行**：层用 `atoi` 逐行解析，注释行会被读成 `0` → 关闭裁剪 → 跑全眼 → 严重掉帧。

日常改配置只改 **运行时目录**（`%LOCALAPPDATA%\OFXR Bridge\RuntimeLayer\<版本>\`）里的那份。桌面上的安装源不会在游戏运行时被读取。

### 游戏内快捷键（开关 NR）

| 快捷键 | 作用 | 出处 / 能否改 |
|---|---|---|
| **PageUp** | **开 / 关神经网络渲染（NR）**，默认开 | 层内置（`openxr_layer.cpp` 每帧轮询 `VK_PRIOR`），**固定不可改**；切换时在 `nr_probe.log` 写 `[switch] neural rendering ON/OFF` |
| **PageDown** | 开 / 关帧生成，默认开 | 层内置（`VK_NEXT`），**固定不可改**；本版不含插帧，通常无可见作用；日志 `[switch] frame generation ON/OFF` |
| **Ctrl+F11** | **在可用网络之间循环切换**（对比不同模型画质/性能，切换时有一声提示音） | `dlssnr-amd.ini` 的 `[Network] Hotkey`（留空=无热键；格式 `Ctrl`/`Shift`/`Alt` + 单键，如 `Alt+F9`） |

要点：

- **最常用的就是 PageUp**：NR 开着时生效，按一下关掉、再按一下开回来。它由层用 `GetAsyncKeyState` 每帧轮询，**游戏窗口没焦点也能响应**（不像一般热键要求窗口在前台）。
- 三个键都只影响「本次运行」，重启游戏后恢复默认（NR 开、默认网络 `CC_SMALL_FP8_OPTIMIZED`）。
- 笔记本键盘没有独立 PageUp/PageDown 时，用 `Fn` 组合键；这两个键写死在层里，想改键只能改源码 `openxr_layer.cpp:518-526` 重编（`VK_PRIOR`/`VK_NEXT`）。
- forwarder 另带一个 **NR Control 图形菜单**（`[NRControl] MenuKey`，默认 **End** 键，本包 `Language=zh-CN`）。它原本是给 OptiScaler / ReShade 注入路线用的（要在游戏 swapchain 的 Present 上绘制）；**在本 OpenXR 层路线下能否弹出未经实测，请以 PageUp / Ctrl+F11 为准**。

---

## 六、验证状态（重要，请如实转述）

| 引擎 / 游戏 | 状态 | 依据 |
|---|---|---|
| **D3D11（VaM）** | ✅ **已验证，NR 命中率 99.0%** | 实机：`asked 17672, ran 17495 (99.0%), passed through 177`；`nr.log` `[nr] process #18000: ran=1 1600x1600 at 222,622 (0.24 ms)` |
| **D3D12（UEVR 类，如 Fallen Doll）** | ⚠️ **路径通、网络在跑，但画面 NR 效果未最终确认** | 网络确实执行（`process #293 ran=1`，`564 evaluations ran the network`），但实机画面是否肉眼可见增强尚未定论；该日志另有未定位的 `EXCEPTION_ACCESS_VIOLATION` |
| **画面偏灰** | ℹ️ **不是 bug** | DLSS5 模型本身的特性，非色彩格式问题 |
| **裁剪区边界接缝** | ✅ 已解决 | v10-soften「方案 A 边缘软化」，由 `nr_fovea.txt` 第 8 行（默认 320）控制 |

> 如果你在 D3D11 游戏里确认能用、或发现某个 D3D12 游戏确实出效果，欢迎反馈，我们更新这张表。请**不要**在没有实机验证的情况下宣称 D3D12 已完全可用。

---

## 七、常见问题（FAQ）

**Q：Arm 了但游戏里没效果？**
1. 确认游戏真的走 OpenXR（不是回退到了 SteamVR/OpenVR）。
2. 确认 `%LOCALAPPDATA%\OFXR Bridge\RuntimeLayer\<版本>\nr.log` 有新的写入和 `ran=1` 行。没有 → 层没被加载。
3. 最常见原因：**游戏以管理员权限运行，而托盘是普通权限**。Khronos OpenXR loader 在**高完整性（管理员）**进程里**不读 HKCU 注册表**，而托盘的层注册写在 HKCU → 管理员进程看不到层。解决办法：要么都用普通权限启动，要么都用管理员启动（且只注册在一个注册表 hive 里，见下）。上游 README 也明确写了：*"Do not run the game as administrator unless the tray is running at the same integrity level."*

**Q：我手动把层同时注册到了 HKLM 和 HKCU，结果游戏崩了/回退 SteamVR？**
同一个层 manifest 同时注册在 HKLM 和 HKCU **不会被去重**，会加载两份 → `StackOverflowException ... OpenXRLoaderBase.CreateSubsystems` → OpenXR 初始化失败 → 游戏回退到 SteamVR。**任何时候都只能保留一份注册。**

**Q：画面偏灰。** 正常，DLSS5 模型特性。

**Q：`nr_fovea.txt` 改了不生效？** 必须重启游戏；且文件里只能有数字。

**Q：能插帧吗？** 本包不含插帧，只有 NR。插帧请用上游 OFXR-Bridge。

---

## 八、从源码构建

- **层**：见 `开发文档\REPO.md` 的构建命令（CMake + VS2022 x64，`-DXRFG_BUILD_LAYER=ON`）。源码在 `OFXR-DLSSNR-AMD-v11-source\layer-ofxr-v010\`。
- **forwarder**：源码在 `OFXR-DLSSNR-AMD-v11-source\forwarder-dlssnr\windows\`，构建脚本在 `windows\build\`（Python/sh + Vulkan-Headers，交叉编译出 `nvngx.dll_dlssnr.dll`）。需要 Vulkan SDK 与相应工具链，属进阶操作。
- 光流 forwarder 的编译环境较特殊（原项目在 Linux 交叉编译 Windows DLL），普通用户**无需**自己编译，直接用 `runtime` 里的现成 DLL 即可。

---

## 九、许可

- 本衍生版本整体遵循 **LGPL-3.0-or-later**（继承上游 OFXR-Bridge）。
- 第三方组件（AMD FidelityFX Optical Flow、Khronos OpenXR SDK、NVIDIA Optical Flow 头文件、Vulkan-Headers 等）各自保留原许可。
- 完整许可文本与声明见 **`LICENSE-与许可声明.md`** 与 `OFXR-DLSSNR-AMD-v11-runtime\OFXR-Bridge\{LICENSE,THIRD_PARTY.md,LICENSES\}`。

---

## 十、致谢

- **OFXR-Bridge** — tig3rmast3r（https://github.com/tig3rmast3r/OFXR-Bridge，LGPL-3.0-or-later）—— OpenXR 层与托盘
- **DLSSNR-AMD** — mochizuki0323（https://gitlab.com/mochizuki0323/DLSSNR-AMD，MIT）—— DLSS5 NR 网络在 AMD Vulkan 上的重实现（本包的 forwarder 内核）
- **RenoDX / RenoDX-DLSS5-Generic** — PEQHUB（https://github.com/PEQHUB/RenoDX-DLSS5-Generic，MIT）—— NR 周边色彩合成与 Passes 着色器
- **OptiScaler** — NR 相关框架/着色器（GPL-3.0）
- **AMD FidelityFX** — Optical Flow / FSR 组件（MIT）
- **Khronos Group** — OpenXR SDK、Vulkan-Headers（Apache-2.0 / MIT）
- **NVIDIA** — Optical Flow SDK 接口头文件（MIT 风格）；DLSS Neural Rendering 神经网络权重归 NVIDIA（专有，见附录）

---

## 附录：模型文件（CC_*.bin）的出处与授权

`dlssnr-amd\` 下有 3 个神经网络模型文件。它们的**权重来自 NVIDIA 的 DLSS Neural Rendering（DLSS5 NR）网络，属 NVIDIA 专有、非开源**。本项目（及其上游 [DLSSNR-AMD](https://gitlab.com/mochizuki0323/DLSSNR-AMD)）只是把这些权重重新打包成能在 AMD 显卡上运行的容器（`NRMODEL1` 格式），**不是 NVIDIA 原厂文件**。

| 文件 | 大小 | 出处 / 说明 |
|---|---|---|
| `CC_SMALL_FP8.bin` | 113,917,248 B | 基础网络。权重从 **NVIDIA 官方 `nvngx_dlssnr.dll`（310.9.16 运行时）** 中提取，按 `NRMODEL1` 容器格式重新打包（599/255 条，逐条 SHA-256 校验） |
| `CC_SILVER_AARDWOLD.bin` | 147,756,560 B | 另一套基础网络（310.8.0 的模型，质量更高）。同样从 NVIDIA 官方 `nvngx_dlssnr.dll` 提取并重新打包 |
| `CC_SMALL_FP8_OPTIMIZED.bin` | 113,959,767 B | `CC_SMALL_FP8` 的**重拟合 / int4 量化优化版**（本包默认使用的网络）；由基础网络 + 包内「差值文件」（每个改动条目 XOR 原条目，`NRXDIFF1`）在安装时还原，本身不含完整 NVIDIA 权重 |

补充说明：

- **作者 / 版权**：以上权重版权归 **NVIDIA** 所有。重新打包、拟合、量化所用的工具（`dlssnr_extract_model.exe` / `extract_model.sh`、`delta_weights.py` 等）属于上游 [DLSSNR-AMD](https://gitlab.com/mochizuki0323/DLSSNR-AMD) 项目的工具链（其 Linux 侧工具未包含在本发布源码包内，本发布只含 Windows 侧构建部分）。
- 两个 `_OPTIMIZED` 版本是对应基础网络经重新拟合 / 量化后的优化权重，仅用于提速，不改变其 NVIDIA 网络来源。
- 上游 OFXR-Bridge 与 DLSSNR-AMD 的官方发布**都从不附带任何模型**——它们明确要求用户用自己驱动里的 `nvngx_dlssnr.dll` 自行提取。本包为了让 AMD 用户开箱即用，预置了这些提取/重打包后的容器，**仅供个人非商业使用，请勿再分发或用于商业用途**。
- 若你是 NVIDIA 或相关权利人，认为本包附带这些权重不妥，请通过发布渠道联系，我们会立即移除。

---

## 十一、免责声明

本软件为实验性项目，按「现状」提供，不附带任何担保。它可能导致游戏崩溃、画面异常、掉帧或无法启动。使用风险自负。发布者与作者不对因使用本软件造成的任何损失负责。请勿用于违反游戏服务条款或当地法律的用途。
