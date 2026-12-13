# 许可与第三方组件声明（Licensing & Third-Party Notices）

本发布包由两部分合成：**OpenXR 层**（衍生自 **OFXR-Bridge**）与 **DLSS5 NR forwarder**（衍生自 **[DLSSNR-AMD](https://gitlab.com/mochizuki0323/DLSSNR-AMD)**，作者 mochizuki0323，MIT）。改造后用于在 AMD 显卡上做 DLSS5 神经网络渲染（NR）。请在使用、修改、再分发前阅读本文件。

---

## 1. 本项目的许可

- **OpenXR 层部分（`XR_APILAYER_XRFrameBridge_diagnostic.dll` 及其源码）：GNU Lesser General Public License v3.0 or later（LGPL-3.0-or-later）**，继承自上游 OFXR-Bridge。
- **DLSS5 NR forwarder 部分（`nvngx.dll_dlssnr.dll` 及其源码）：MIT**，继承自上游 [DLSSNR-AMD](https://gitlab.com/mochizuki0323/DLSSNR-AMD)（作者 mochizuki0323），并含 [RenoDX-DLSS5-Generic](https://github.com/PEQHUB/RenoDX-DLSS5-Generic)（MIT）着色器/合成逻辑。
- 作为一个整体发布包分发时，按 **LGPL-3.0-or-later**（其中 MIT 部分本就兼容 LGPL）。
- 完整文本：`LICENSES\OFXR-LGPL-3.0.txt`（7,817 B）、`LICENSES\GPL-3.0-or-later.txt`（35,823 B）；MIT 见 forwarder 源码内的 SPDX 头部与 `RenoDX_ATTRIBUTION.txt`。
- 上游项目：OFXR-Bridge https://github.com/tig3rmast3r/OFXR-Bridge （作者 tig3rmast3r）；DLSSNR-AMD https://gitlab.com/mochizuki0323/DLSSNR-AMD （作者 mochizuki0323）。
- 上游托盘与层文档原样保留在 `OFXR-DLSSNR-AMD-v11-runtime\OFXR-Bridge\{README.md, LICENSE, THIRD_PARTY.md, LICENSES\}`。

LGPL-3.0 要点（非法律意见，仅供理解）：
- 你可以自由使用、修改、再分发本作品。
- 再分发**修改后的层 DLL**时，必须以 LGPL-3.0 提供其**对应源码**（本包已附 `OFXR-DLSSNR-AMD-v11-source\layer-ofxr-v010\`）；再分发 **forwarder DLL** 时按 MIT 保留版权与许可声明即可（本包已附 `forwarder-dlssnr\`）。
- 以动态链接方式使用（不修改、不静态合并）的情况下，你自己的程序不必开源。

---

## 2. 第三方组件与各自许可

本项目使用了以下第三方代码/资源，各自保留其原始许可，与本项目许可并行有效：

| 组件 | 用途 | 许可 | 许可文本 |
|---|---|---|---|
| **OFXR-Bridge**（tig3rmast3r） | OpenXR 层基础、托盘 | LGPL-3.0-or-later | `OFXR-LGPL-3.0.txt` |
| **DLSSNR-AMD**（mochizuki0323） | DLSS5 NR 网络在 AMD Vulkan 上的重实现（forwarder 内核） | MIT | forwarder 源码内 SPDX 头部；https://gitlab.com/mochizuki0323/DLSSNR-AMD |
| **OptiScaler** 组件 | NR 相关着色器/框架 | GPL-3.0 | `OptiScaler-GPL-3.0.txt` |
| **RenoDX / DLSS5-Generic** | 色彩合成 / NR 回写逻辑（MIT） | MIT | 见源码内 SPDX 注释与 `RenoDX_ATTRIBUTION.txt` |
| **AMD FidelityFX SDK** v1.1.4（Optical Flow / FSR） | 光流与超分组件 | MIT | `AMD-FidelityFX-MIT.txt` / `AMD-FidelityFX-LICENSE.txt` |
| **Khronos OpenXR-SDK** | OpenXR 头文件（release-1.1.61） | Apache-2.0 OR MIT | `Khronos-Apache-2.0.txt`、`Khronos-MIT.txt`（在上游 LICENSES\ 内） |
| **Khronos Vulkan-Headers** | forwarder 构建头文件 | Apache-2.0 / MIT | `Vulkan-Headers-LICENSE.md` |
| **NVIDIA Optical Flow SDK** 接口头文件 | 光流接口（仅头文件，不链接二进制） | MIT 风格 | `NVIDIA-Optical-Flow-Headers.txt` |
| **NVIDIA DLSS SDK / 运行库** | DLSS 模型/运行库相关声明 | NVIDIA 原厂许可 | `NVIDIA-DLSS-LICENSE.txt`、`NVIDIA-DLSS.txt` |
| **NVIDIA DLSS Neural Rendering 模型权重**（`CC_*.bin`） | 3 个 NR 网络权重（从 `nvngx_dlssnr.dll` 提取/重打包） | NVIDIA 专有（非开源，仅个人非商业使用） | 见 §3.1；`NVIDIA-DLSS-LICENSE.txt` |
| **Dear ImGui** | 设置面板 UI | MIT | `Dear-ImGui-LICENSE.txt` |
| **Atkinson Hyperlegible** 字体 | 设置面板字体 | SIL OFL 1.1 | `Atkinson-Hyperlegible-OFL.txt` |
| **OpenVR** | VR 接口头文件相关 | BSD-3-Clause | `OpenVR-BSD-3-Clause.txt` |
| **UEVR API** | 相关接口 | MIT | `UEVR-API-MIT.txt` |
| **Zydis / Zycore** | 反汇编/指令解码 | MIT | `Zydis-MIT.txt`、`Zycore-MIT.txt` |
| **SafetyHook** | hook 相关 | Boost-1.0 | `SafetyHook-Boost-1.0.txt` |
| **MSVC 运行库** | app-local CRT（仅 forwarder 构建环境） | Microsoft 可再分发条款 | `MSVC_CRT_LICENSE.rtf` |

完整来源与供应商声明（含各组件适配说明）见 `LICENSES\ATTRIBUTION.md`（源自上游 v0.3.3 包）。

---

## 3. 关于 DLSS / NVIDIA

- 本包**不包含** NVIDIA 官方的神经网络渲染运行库 `nvngx_dlssnr.dll`（那是需要 RTX 显卡的 NVIDIA 组件）。
- 本包里的 `nvngx.dll_dlssnr.dll` 是**本项目基于开源项目 [DLSSNR-AMD](https://gitlab.com/mochizuki0323/DLSSNR-AMD)（MIT）构建的 forwarder**，把 DLSS5 网络重实现为 Vulkan compute shader 跑在 AMD 显卡上，与 NVIDIA 官方 DLL 无关，只是沿用了同名的加载约定。
- 名称中的 "DLSS5"「DLSS Neural Rendering」指使用的神经网络模型/技术路线，不代表 NVIDIA 官方产品授权或背书。

### 3.1 模型文件（CC_*.bin）的出处与授权

`dlssnr-amd\` 下附带 3 个神经网络模型文件，其**权重来源是 NVIDIA 的 DLSS Neural Rendering（DLSS5 NR）网络，版权归 NVIDIA，属专有、非开源**：

| 文件 | 大小 | 出处 |
|---|---|---|
| `CC_SMALL_FP8.bin` | 113,917,248 B | 从 NVIDIA 官方 `nvngx_dlssnr.dll`（310.9.16 运行时）提取、按 `NRMODEL1` 容器格式重新打包（逐条 SHA-256 校验） |
| `CC_SILVER_AARDWOLD.bin` | 147,756,560 B | 同上，另一套（310.8.0 的，质量更高）基础网络 |
| `CC_SMALL_FP8_OPTIMIZED.bin` | 113,959,767 B | `CC_SMALL_FP8` 的重拟合 / int4 量化优化版（默认网络）；由基础网络 + 包内差值文件（XOR，`NRXDIFF1`）在安装时还原，本身不含完整 NVIDIA 权重 |

- **版权 / 作者**：上述权重版权归 **NVIDIA**。打包、拟合与提取工具（`dlssnr_extract_model.exe` / `extract_model.sh`、`delta_weights.py` 等）属上游 [DLSSNR-AMD](https://gitlab.com/mochizuki0323/DLSSNR-AMD) 项目的工具链（其 Linux 侧工具**未包含在本发布源码包内**）。
- 上游 OFXR-Bridge 与 DLSSNR-AMD 官方发布**都从不附带任何模型**，均要求用户用自己驱动中的 `nvngx_dlssnr.dll` 自行提取。本包出于 AMD 用户开箱即用的目的预置了这些提取/重打包容器，**仅供个人非商业使用**。
- 若你是 NVIDIA 或相关权利人，认为本包附带这些权重不妥，请联系发布渠道，我们会立即移除。

---

## 4. 声明

- 本软件为实验性、非官方项目，与 AMD、NVIDIA、Khronos、Battlestate Games、Skyrim/上古卷轴相关方、tig3rmast3r、mochizuki0323 均无隶属或背书关系。
- 若你是上述任一组件权利人，认为本包的使用方式不当，请通过发布渠道联系，我们会及时处理。

---

## 5. 对应源码

- **层 DLL 源码（LGPL 合规）**：`OFXR-DLSSNR-AMD-v11-source\layer-ofxr-v010\`（分支 `d3d11-nr`，HEAD `e99b141`）
- **forwarder 源码（MIT 合规）**：`OFXR-DLSSNR-AMD-v11-source\forwarder-dlssnr\windows\`（源自 DLSSNR-AMD）
- 可选诊断补丁：`OFXR-DLSSNR-AMD-v11-source\patches\optional-reason-log.patch`
