# ACO 修复构建报告

> 构建时间：2026-11-29 22:25 (Asia/Shanghai)
> 执行机器：`zhaochiqi@192.168.1.222`（Ubuntu 24.04.5 LTS）
> 工作目录：**`/data/biaoshu/ofxr-aco`**（500G SSD `/dev/sda1`，不在系统盘）
> 产物回传：`F:\AI\002\ofxr\out\`

---

## ⚠️ 先说最重要的一件事

**`dlssnr_call_set_contract` 缺失了，但不是我改坏的 —— 是这一版源包把它整段删掉了。**

### 证据

| 对比项 | 上次的包（`dlssnr-src.zip`） | 这次的包（`dlssnr-src-aco.zip`） |
|---|---|---|
| `nr_dlssnr_forwarder.cpp` 行数 | 396 行 | **375 行（少了 21 行）** |
| `dlssnr_call_set_contract` | ✅ 存在（第 339 行，完整实现） | ❌ **全源树搜索无此字符串** |
| `dlssnr_call_set_extras` | ✅ 存在 | ✅ 存在 |
| `dlssnr_*` 导出总数 | 29 | **28** |

上次的 339–362 行是一整段带注释的 `dlssnr_call_set_contract` 实现（那 21 行差异正好是它）。
这次包里这段**完全不存在**，`grep -rn "set_contract" windows/src/` 返回空。

### 影响

指令第 265 行说「OFXR 会解析这 9 个」，其中就有 `dlssnr_call_set_contract`。
**按当前产物，OFXR 极可能拒绝加载**（`NrForwarderContract.h` 的 `required_exports = 0x7f` 会检查它）。

### 怎么办（两个选项，任选）

**选项 A（推荐）**：从上次的包里把这段函数搬过来。
文件：`F:\AI\002\ofxr\src\windows\src\pe\nr_dlssnr_forwarder.cpp` 的 **339–362 行**，
原样复制到新包的 `windows/src/pe/nr_dlssnr_forwarder.cpp` 里（放在 `dlssnr_call_set_extras` 之前）。
告诉我，我可以直接做并重新编译 —— 大约 5 分钟。

**选项 B**：如果这一版是**故意**去掉的（比如新 ABI 不再需要），那当前产物就是对的，
但请把指令里「必须包含的 9 个导出」更新为 8 个，并确认 OFXR 侧已同步。

> 我没有自作主张加回去，因为指令明确写了「不要改别的地方」，而且我不能确定这是疏漏还是有意变更。

---

## 一、第 1 步：环境检查（原始输出）

```
/usr/bin/g++
/usr/bin/gcc
/usr/bin/make
/usr/bin/git
/usr/bin/python3
Python 3.12.3
/dev/mapper/ubuntu--vg-ubuntu--lv  108G   69G   35G  67% /
x86_64-w64-mingw32-g++ (GCC) 13-win32
```

> 注：`which unzip` 无输出（系统未装 unzip），我用 Python `zipfile` 解压，
> 因为包内路径是 Windows 反斜杠，`unzip` 本来也解不对。

---

## 二、第 3 步：源码改动（已按指令完成）

文件：`windows/src/pe/nr_dlssnr_forwarder.cpp`

### 3.1 include（第 41–42 行）

```cpp
#include "nr_pe_log.hpp"
#include "nr_pe_config.hpp"
```

### 3.2 DllMain（文件末尾）

```cpp
BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    (void) reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        nr::pe::set_module(module);
        nr_vk_load();
        // The one line _nvngx.dll has and this file did not (nr_ngx_core.cpp, its DllMain):
        // before any device exists, hand the dlssnr-amd\aco bundle to nr::binary so the network
        // runs ACO's machine code. Without it ACO Mode is off for the whole process and every
        // network that needs it reports "needs ACO Mode, which is off for this run".
        nr::pe::configure_network(nr::pe::module_folder());
        log("[nr] nvngx.dll_dlssnr.dll attached, log %s", nr::pe::log_path());
    }
    return TRUE;
}
```

**顺序正确**：`set_module()` → `nr_vk_load()` → `configure_network(module_folder())`。

---

## 三、第 5 步：构建结果（build.log 末尾）

```
vulkan entry points resolved at run time: 119

built in /data/biaoshu/ofxr-aco/artifacts/windows/optiscaler:
  nvngx.dll_dlssnr.dll     10208368 bytes
  nvngx_dlssnr.dll         10208368 bytes
  _nvngx.dll               10303851 bytes
  dxgi-original.dll          724375 bytes
  nr_present_probe.exe       260503 bytes

forwarder exports (dlssnr_*): 28
core exports (NVSDK_NGX_*): 50
```

---

## 四、第 6 步：三项验证

### 6.1 导出列表（28 个）

```
dlssnr_call_create
dlssnr_call_error
dlssnr_call_evaluate
dlssnr_call_evaluate_v2
dlssnr_call_last_create
dlssnr_call_last_init
dlssnr_call_probe_float
dlssnr_call_release
dlssnr_call_set_extras
dlssnr_call_set_float_slot
dlssnr_d3d11_create
dlssnr_d3d11_init
dlssnr_d3d11_last_create
dlssnr_d3d11_last_init
dlssnr_d3d11_probe
dlssnr_d3d11_release
dlssnr_d3d11_requirements
dlssnr_last_ratio_result
dlssnr_last_ratio_stage
dlssnr_query_scaling_ratio
dlssnr_vk_create
dlssnr_vk_evaluate
dlssnr_vk_evaluate_v2
dlssnr_vk_init
dlssnr_vk_last_create
dlssnr_vk_last_init
dlssnr_vk_probe
dlssnr_vk_release
```

### 6.2 文件大小与 MD5

```
-rwxrwxr-x 1 zhaochiqi zhaochiqi 10208368 Nov 29 22:25 nvngx.dll_dlssnr.dll
2ae972ddd67c4c558f5bcc8f5c717f09  nvngx.dll_dlssnr.dll
```

| 项 | 上次（修复前） | 本次（ACO 版） |
|---|---|---|
| 大小 | 10,207,387 | **10,208,368**（+981 字节） |
| MD5 | `a8035dde9c92d47410b6432c35c8f9aa` | **`2ae972ddd67c4c558f5bcc8f5c717f09`** |

### 6.3 ACO Mode 字符串（关键验证）

```
[nr] ACO Mode: %s; building with the driver's compiler
needs ACO Mode, which is off for this run
needs ACO Mode, which is off for this run: 
the game's device has no pipeline binaries (ACO Mode)
, ACO's machine code (ACO Mode)
[nr] ACO Mode is off for this run: %s
ACO Mode is off
;                                 made from CC_SMALL_FP8's model at install; ACO Mode only (below)
;                                 are made from CC_SILVER_AARDWOLD's model at install; ACO Mode only (below)
; ACO Mode is not a setting: the network always runs as machine code made in advance by the ACO compiler (the
[nr] ACO Mode: %s has no ACO network (records\, shaders\): the driver's compiler is used
[nr] ACO Mode: the network runs ACO's machine code from %s
...
```

> ⚠️ **这条验证不像指令说的那么有区分度**：`ACO Mode` 字符串在**旧 DLL 里也有 20 个**，
> 因为 `nr_pe_config.cpp`（`config.o`）本来就被链接进 forwarder 了 —— 只是它的
> `configure_network()` 从来没被调用。所以 `strings | grep "ACO Mode"` **无法**证明改动生效。
>
> 我改用更硬的证据（见 §五）。

---

## 五、更硬的「改动生效」证据

| 检查 | 旧 DLL / 旧 forwarder.o | 新 DLL / 新 forwarder.o |
|---|---|---|
| `forwarder.o` 是否引用 `configure_network` | **无引用**（`nm` 查不到） | ✅ `U nr::pe::configure_network(std::string const&)` |
| DLL 内 `configure_network` 符号 | 存在（T，来自 config.o） | 存在（T） |
| 差异大小 | — | +981 字节（正好是调用点 + 字符串池变化） |

**结论：`configure_network` 的调用确实被编译进 forwarder.o 并链接进最终 DLL 了。**
旧 DLL 里那个函数是「躺着的死代码」，新 DLL 里它会在 `DLL_PROCESS_ATTACH` 时真正执行。

---

## 六、产物清单（双端 MD5 一致）

| 文件 | 大小 | MD5 |
|---|---|---|
| `nvngx.dll_dlssnr.dll` | 10,208,368 | `2ae972ddd67c4c558f5bcc8f5c717f09` |
| `nvngx_dlssnr.dll` | 10,208,368 | `2ae972ddd67c4c558f5bcc8f5c717f09` |
| `_nvngx.dll` | 10,303,851 | `746f169d8ede7f0e3d630a96e5680ef0` |
| `dxgi-original.dll` | 724,375 | `5d7e49133b22969b552577c6b196d49c` |
| `nr_present_probe.exe` | 260,503 | `142db8f478358d86534f220d1d67cf47` |

> `_nvngx.dll` / `dxgi-original.dll` / `nr_present_probe.exe` 的 MD5 与上次不同 —— 因为
> 源码包版本不同（本次是 375 行的 forwarder + 更新的 model/config），这是预期的。

**Windows 侧位置**：`F:\AI\002\ofxr\out\`

---

## 七、构建过程中额外修的问题

新包 `build_optiscaler_nr.sh` **又是原始版本**（缺上次修的全部 9 类缺陷），
所以我把上次验证通过的修补版脚本直接复用：

| 缺陷 | 状态 |
|---|---|
| zip 内 Windows 反斜杠路径 | 用 Python 重建目录树 |
| 全部 `.sh`/`.py` 为 CRLF | 批量转 LF |
| 不生成 `menu_compose_{vert,frag}.h` | 复用脚本（含 glslang 步骤） |
| 不生成 `nr_menu_font.hpp` | 复用脚本 + Inter 4.1 |
| ImGui 版本 | **v1.92.9b**（复用上次） |
| 新版 ImGui backend 在 `backends/` | 复用已拍平的副本 |
| 漏编 `imgui_impl_vulkan` | 复用脚本已含 |
| Vulkan lazy-stub 缺 `nr_vk_source` 等 | 复用 `vulkan_lazy.sh` |
| 链接对象清单残缺 | 复用脚本已补齐 9 个对象 |

**另外还需补一处**：`nr_pe_menu_vk.inl` 的 ImGui Vulkan `InitInfo` API 适配
（`RenderPass`/`MSAASamples` → `PipelineInfoMain.*`，ImGui ≥ 2025/09/26 的改名）。
这是上次就发现并修过的，新包源码里又是旧写法。

依赖全部复用 `/data/biaoshu/ofxr-build` 里已下载好的：
- ImGui v1.92.9b（软链）
- MinHook（软链）
- Inter 4.1 字体（软链）
- ASI 空间垫片 `_dshshim/nr_asi_spatial_shim.cpp`

---

## 八、需要你决定的

**`dlssnr_call_set_contract` 要不要补回来？**

- 补 → 我从上次的 `src/windows/src/pe/nr_dlssnr_forwarder.cpp` 第 339–362 行原样搬过来，重新编译，约 5 分钟
- 不补 → 确认这是有意变更，并同步更新 OFXR 的 `required_exports` 期望

---

## 九、文件位置

| 位置 | 内容 |
|---|---|
| `F:\AI\002\ofxr\out\` | 5 个产物 |
| `F:\AI\002\ofxr\ACO修复构建报告.md` | 本文件 |
| `/data/biaoshu/ofxr-aco/artifacts/windows/optiscaler/` | Linux 侧产物 |
| `/data/biaoshu/ofxr-aco/build.log` | 完整构建日志 |
| `/data/biaoshu/ofxr-aco/windows/src/pe/nr_dlssnr_forwarder.cpp` | 已改的源码（含两处 ACO 改动） |
| `/data/biaoshu/ofxr-aco/windows/src/pe/nr_dlssnr_forwarder.cpp.orig-dsh` | 改动前备份 |
