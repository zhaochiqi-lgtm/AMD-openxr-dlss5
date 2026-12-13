# 仓库说明（REPO）

本项目用 git 做**本地**版本控制（没有远程仓库）。两个仓库各自负责一件事：

| 仓库 | 路径 | 分支 | 内容 |
|---|---|---|---|
| 项目仓库 | `F:\AI\001\openxr-dlss5` | `main` | 文档、构建记录、源码快照、排查脚本、产物清单 |
| 层源码仓库 | `F:\AI\001\openxr-dlss5\deps\ofxr-v010` | `d3d11-nr` | OFXR-Bridge 层源码（含 `src/nr/`），可编译出 `6BED16E6` |

---

## 一、项目仓库 `F:\AI\001\openxr-dlss5`

### 跟踪什么

- **文档**：`转交文档.md`、`开发文档-DLSSNR-AMD.md`、`文档\`（方案 A/B 设计稿）
- **实机记录**：`VaM-OFXR-NR-实机收尾日志.md`、`D3D11-NR-实现与验证报告.md`、`FallenDoll-OFXR-NR-开发日志.md`
- **构建记录**：`build\*.md`（v1→v8 每轮构建报告与给远程 agent 的指令）
- **源码快照**：`scratch\dlssnr-src-*\windows\`（8 个 DLL 源码副本，每轮改动的完整留档）
- **排查脚本**：`scratch\*.py`、`scratch\*.ps1`
- **产物清单**：`ARTIFACTS.md`（DLL / 部署包 / 版本备份的大小与 MD5）

### 不跟踪什么（`.gitignore`）

| 排除项 | 原因 | 去哪找 |
|---|---|---|
| `build\_versions\` | 8 个版本 × 5 个 DLL，242 MB | `ARTIFACTS.md` 有每份 MD5 |
| `build\archive-v4\` | 完整部署包，242 MB | `build\OFXR-DLSSNR-v4-独立部署版.zip` |
| `build\out\`、`build\artifacts\` | 远程回传的 DLL | 可从 `build\*.zip` 重建 |
| `*.zip` | 源码包 5–122 MB | 保留在工作区，不入库 |
| `*.dll/*.exe/*.spv/*.nra/*.nrp` | 二进制 | 同上 |
| `build\src\toolchain\`、`scratch\*\toolchain\` | 第三方 Vulkan-Headers（41 MB×8） | 可重新 clone |

**为什么这样分**：文本快照只有 60 MB，能装下每一轮改动的完整历史；二进制有 1 GB 以上，
且都能由源码包或部署 zip 重建，用 `ARTIFACTS.md` 里的 MD5 校验即可。

### 常用命令

```powershell
cd F:\AI\001\openxr-dlss5
git log --oneline            # 历史
git status                   # 当前改动
git add -A; git commit -m "说明"
```

---

## 二、层源码仓库 `F:\AI\001\openxr-dlss5\deps\ofxr-v010`

### 为什么单独一个仓库

`F:\AI\001\openxr-dlss5` 里的 `build\src\` 是**DLSSNR forwarder**（远程 Linux 交叉编译）的源码；
层（`XR_APILAYER_XRFrameBridge_diagnostic.dll`）的源码在 `F:\AI\001\openxr-dlss5\deps\ofxr-v010`，
它是 OFXR-Bridge 的上游 git 仓库加上我们的 `src/nr/` 改动。

> ⚠️ `F:\AI\001\游戏1\ofxr-v010` 是官方 v0.1.0 干净副本（无 `src/nr`），不要搞混。

### 分支约定

- `master`（或上游默认分支）：上游原始状态，不动
- `d3d11-nr`：**当前工作分支**，D3D11 NR 实现 + 跨会话队列复用（`34a4b04` → `5fce6e1` → `f4fa537`）
- `dlssnr-amd`：v4-subrect 层源码基线，D3D12 路径参考

```powershell
cd F:\AI\001\openxr-dlss5\deps\ofxr-v010
git log --oneline d3d11-nr       # f4fa537 是最新
git diff dlssnr-amd --stat       # 相对 D3D12 基线改了什么
```

### 构建

```powershell
$cmake = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
& $cmake --build F:\AI\001\openxr-dlss5\deps\ofxr-v010\build --config Release --target XR_APILAYER_XRFrameBridge_diagnostic
# 产物：build\Release\XR_APILAYER_XRFrameBridge_diagnostic.dll（应得 MD5 6BED16E6…）
```

> 该仓库的 `.gitignore` 来自上游：`build*/`、`*.dll`、`external/FidelityFX-SDK-*` 均不入库。
> 其余 `external\` 下的第三方头文件（8 个 tracked）沿用上游原样，不要动。
>
> ⚠️ 这是 **shallow clone**（只有 `e910e68` 一个提交，且被 graft 成根）。
> 不要 `git push` 到 origin —— 没有完整历史，也无意发布。

---

## 三、新增文件放哪

| 内容 | 放哪 | 是否入库 |
|---|---|---|
| 新的构建报告 / 指令文档 | `build\` 或根目录 | ✅ |
| 新的设计文档 | `文档\` | ✅ |
| 新的 DLL 源码快照 | `scratch\dlssnr-src-<版本>\` | ✅（toolchain 除外） |
| 新的 DLL / 部署包 | `build\_versions\<版本>\` | ❌，但要在 `ARTIFACTS.md` 补一行 MD5 |
| 层源码改动 | `F:\AI\001\openxr-dlss5\deps\ofxr-v010`，提交到 `dlssnr-amd` | ✅ |

---

## 四、当前基线（2026-12-01）

| 项 | 值 |
|---|---|
| 可用版本 | **v10-soften + D3D11 NR**：层 `6BED16E6` + nvngx `25D347B4`（10,225,708 字节） |
| 部署位置 | `C:\Users\35051\AppData\Local\OFXR Bridge\RuntimeLayer\v059\`（运行时目录）**＋** `...\EasyUEVR-3dofAvowed\OFXR-v010-NR\ofxr\`（tray 安装源，两处必须一致） |
| 已解决 | 裁剪区边界明暗接缝（方案 A 边缘软化）；ACO 优化网络已启用；**D3D11 游戏（VaM）走层端 NR，实机 99.0% 命中** |
| 已知问题 | 无。**画面偏灰是 DLSS5 模型特性，不是缺陷**（2026-12-01 确认） |
| 下一步候选 | 方案 B（菱形旋转，可与 A 叠加）/ 继续 spatial（v9 未编译）/ NR 性能 A/B |
| 上一版 | v4-subrect：层 `914B9D96` + nvngx `8F0C3FE1`（硬边界；备份在各部署目录） |

> **v10-soften 不改层**：`nr_fovea.txt` 第 8 行（软化带宽，320）只被 forwarder 读取，
> 层只读前 7 行。要关掉软化，把它改成 `0` 即可，不用换 DLL。
>
> ⚠️ **不要再花时间查「发灰」**：`NR_DIRECT_IN` 那条线已确认与画质无关，
> 偏灰是 DLSS5 模型本身的特性。

---

## 五、部署与配置位置（2026-12-01 实测更正）

### 只有 v059 是运行时目录

| 路径 | 作用 | 运行时读取 |
|---|---|---|
| `C:\Users\35051\AppData\Local\OFXR Bridge\RuntimeLayer\v059\` | **运行时** | ✅ 是 |
| `C:\Users\35051\Desktop\EasyUEVR-3dofAvowed\ofxr1\ofxr\` | 安装源/备份 | ❌ 否 |
| `C:\Users\35051\Desktop\EasyUEVR-3dofAvowed\OFXR-v010-NR\ofxr\` | 安装源/备份 | ❌ 否 |

**日常改配置只改 v059。** 桌面两个目录是安装源，游戏运行时不读。

**源码依据**（所有配置都相对 DLL 自身目录，不是绝对路径）：

| 文件 | 读取者 | 代码位置 |
|---|---|---|
| `nr_fovea.txt` / `nr_debug.txt` | 层 DLL | `eye_processor.cpp:451`，`module_directory()` 用 `GetModuleHandleExW(FROM_ADDRESS)` |
| `nvngx.dll_dlssnr.dll` | 层加载 | `nr_runtime.cpp:417`，`module_dir + "\\nvngx.dll_dlssnr.dll"` |
| `dlssnr-amd.ini` | forwarder | `nr_pe_config.cpp:1846`，`module_folder() + "\\dlssnr-amd.ini"` |

OpenXR 层注册表指向 v059 → 层从 v059 加载 → `module_directory()` = v059 → 所有配置从 v059 读。

**托盘 `OFXRBridgeTray` 不碰配置文件**：只操作 `tray.ini`、`ofxr_bridge.ini`、层 DLL 和 json 清单。
实测托盘 9:29:26 启动 Arm，只写了 `ofxr_bridge.ini`(9:29:32)，`nr_fovea.txt` /
`dlssnr-amd.ini` / `nvngx.dll_dlssnr.dll` 时间戳均未变。`CopyFileW` 只用于装卸层 DLL。

> ⚠️ **层 DLL 例外（2026-12-01 实测踩到）**：托盘每次启动都会把
> `...\EasyUEVR-3dofAvowed\OFXR-v010-NR\ofxr\XR_APILAYER_XRFrameBridge_diagnostic.dll`
> 覆盖到 `v059\`。只改 v059 不改 tray 自带副本，托盘一起就被打回旧版
> （19:49 托盘重启后 v059 从 `D1B4F8F8` 变回 `914B9D96`）。
> **换层 DLL 必须两个位置一起写。**

> 旧文档说「三处必须同步，否则托盘 Arm 互相覆盖」——**错误，已更正**。
> 两个托盘互相独立，各管自己目录下的 `ofxr\`。
>
> **唯一例外**：重装托盘时安装脚本会从源目录复制到 v059。重装前要把源目录配置也改好。

### 各文件改哪里

| 要改什么 | 文件 |
|---|---|
| 裁剪尺寸、上下位置 | `v059\nr_fovea.txt`（第 1 行 / 第 3 行） |
| 网络、日志、`[Network]` | `v059\dlssnr-amd.ini` |
| forwarder | 覆盖 `v059\nvngx.dll_dlssnr.dll`（+ `nvngx_dlssnr.dll`） |
| 层 | 覆盖 `v059\XR_APILAYER_XRFrameBridge_diagnostic.dll` |

### `nr_fovea.txt` 不能加注释

层用 `fgets` + `std::atoi` 逐行读（`eye_processor.cpp:451-490`），**每行必须是纯数字**。
行首加 `;` 或 `#` 会被 `atoi` 解析为 **0**，第 1 行变成 0 = 关闭裁剪 = 跑全眼 = 严重掉帧。
想写说明就另建文件。详细见 `转交文档.md` §六。

---

## 附：依赖目录结构（2026-12-01 迁移后）

原先散在 `F:\ofxr-deps\` 的三个目录已全部迁入项目空间，外部不再有引用：

```
F:\AI\001\openxr-dlss5\deps\
    ofxr-v010\      372 MB   OFXR-Bridge 层源码（git 分支 dlssnr-amd，含 src\nr\）
    ffx-build\      3.2 MB   FidelityFX 构建产物
    ffx-extract\    1,039 MB FidelityFX SDK 解包
```

**迁移做了什么**

| 项 | 处理 |
|---|---|
| 源码 git 仓库 | 完整迁移，`dlssnr-amd` 分支与全部提交保留 |
| CMake 构建目录 | 缓存记录的是绝对路径，迁移后**必须重新 configure** |
| 文档里的路径引用 | 13 个文件、41 处，已全部改为新路径 |
| 旧目录 `F:\ofxr-deps` | 改名为 `F:\ofxr-deps-MOVED-<时间戳>`，确认无误后可删 |

**重新配置构建目录**（迁移后一次性）

```powershell
$src = "F:\AI\001\openxr-dlss5\deps\ofxr-v010"
$build = "$src\build"
$cmake = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"

# 旧缓存指向原路径，必须先删
Remove-Item "$build\CMakeCache.txt" -Force -ErrorAction SilentlyContinue
Remove-Item "$build\CMakeFiles" -Recurse -Force -ErrorAction SilentlyContinue

& $cmake -S $src -B $build -G "Visual Studio 17 2022" -A x64 `
    -DXRFG_BUILD_LAYER=ON -DXRFG_BUILD_TESTS=OFF -DXRFG_BUILD_STANDALONE=ON

& $cmake --build $build --config Release --target XR_APILAYER_XRFrameBridge_diagnostic
```

产物：`deps\ofxr-v010\build\Release\XR_APILAYER_XRFrameBridge_diagnostic.dll`