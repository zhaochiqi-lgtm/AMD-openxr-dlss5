# 队列级 evaluate 构建报告

> 构建时间：2026-11-29 23:30 (Asia/Shanghai)
> 执行机器：`zhaochiqi@192.168.1.222`（Ubuntu 24.04.5 LTS）
> 工作目录：**`/data/biaoshu/ofxr-queue`**（500G SSD `/dev/sda1`，不在系统盘）
> 产物回传：`F:\AI\002\ofxr\out\`

---

## 一、结果：✅ 成功

```
vulkan entry points resolved at run time: 119

built in /data/biaoshu/ofxr-queue/artifacts/windows/optiscaler:
  nvngx.dll_dlssnr.dll     10209604 bytes
  nvngx_dlssnr.dll         10209604 bytes
  _nvngx.dll               10305042 bytes
  dxgi-original.dll          724375 bytes
  nr_present_probe.exe       260503 bytes

forwarder exports (dlssnr_*): 29
core exports (NVSDK_NGX_*): 50
```

---

## 二、第 6 步验证输出

### 2.1 导出列表（29 个 ✅）

```
dlssnr_call_create
dlssnr_call_error
dlssnr_call_evaluate
dlssnr_call_evaluate_queue      ← 本次新增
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

**计数：29**（上次 28 + 本次 1）✅

### 2.2 新导出存在（关键验收条件）

```
	[   3] dlssnr_call_evaluate_queue
```
✅ **找到**

### 2.3 `run_d3d12_queue` 符号

```
objdump -p ... | grep -c "run_d3d12_queue"
0
```
指令说「返回 0 也正常（MinGW 符号可能被内联/本地化）」—— 确实如此，`objdump -p` 只列
**导入/导出表**，`run_d3d12_queue` 是 DLL 内部符号，不在表里。

**我用 `nm` 做了硬验证（见 §三），符号和调用链都在。**

### 2.4 大小与 MD5

```
-rwxrwxr-x 1 zhaochiqi zhaochiqi 10209604 Nov 29 23:30 nvngx.dll_dlssnr.dll
98409c8762dded63ed73390fe3493320  nvngx.dll_dlssnr.dll
```

| 版本 | 大小 | MD5 |
|---|---|---|
| 初版（无 ACO） | 10,207,387 | `a8035dde9c92d47410b6432c35c8f9aa` |
| ACO 版 | 10,208,368 | `2ae972ddd67c4c558f5bcc8f5c717f09` |
| **队列版（本次）** | **10,209,604** | **`98409c8762dded63ed73390fe3493320`** |

本次比 ACO 版 **+1,236 字节**。

---

## 三、调用链硬验证（比导出名更硬的证据）

| # | 检查 | 结果 |
|---|---|---|
| 1 | `forwarder.o` 引用 `evaluate_d3d12_queue` | ✅ `U nr::dlssnr::evaluate_d3d12_queue(ID3D12Device*, ID3D12CommandQueue*, ...)` |
| 2 | `model.o` 引用 `run_d3d12_queue` | ✅ `U nr::pe::Session::run_d3d12_queue(D3D12QueueFrame const&, Controls const&)` |
| 3 | DLL 内 `run_d3d12_queue` 定义 | ✅ `T nr::pe::Session::run_d3d12_queue(...)` |
| 4 | DLL 内 `evaluate_d3d12_queue` 定义 | ✅ `T nr::dlssnr::evaluate_d3d12_queue(...)` |
| 5 | ACO 改动仍在（`forwarder.o` 引用 `configure_network`） | ✅ 计数 = 1 |

**完整链路**：
```
dlssnr_call_evaluate_queue  (导出)
  → nr::dlssnr::evaluate_d3d12_queue  (model.cpp)
    → nr::pe::Session::run_d3d12_queue  (nr_pe_session.cpp)
      → next_own_list / run_after / ExecuteCommandLists / Signal
```

---

## 四、4 个必须保留的导出

| 符号 | 状态 |
|---|---|
| `dlssnr_call_create` | ✅ |
| `dlssnr_call_evaluate_v2` | ✅ |
| `dlssnr_call_release` | ✅ |
| `dlssnr_call_set_extras` | ✅ |
| **`dlssnr_call_evaluate_queue`**（新增第 5 个） | ✅ |

---

## 五、源包核验（第 3 步）

按指令确认源包已打好 3 处补丁，未改任何业务代码：

| 文件 | 检查项 | 结果 |
|---|---|---|
| `nr_dlssnr_forwarder.cpp` | `#include "nr_pe_config.hpp"` | ✅ 1 处 |
| | `configure_network(nr::pe::module_folder())` | ✅ 1 处 |
| | `dlssnr_call_evaluate_queue` 导出 | ✅ 1 处（第 336 行） |
| `nr_dlssnr_model.hpp` | `evaluate_d3d12_queue` 声明 | ✅ 第 105 行 |
| `nr_dlssnr_model.cpp` | `evaluate_d3d12_queue` 实现 | ✅ 第 1854 行 |
| `nr_pe_session.hpp` | `run_d3d12_queue` 声明 | ✅ 第 259 行 |

---

## 六、本次额外需要修的一处（源包疏漏）

**`nr_dlssnr_model.hpp` 缺 `ID3D12CommandQueue` 前向声明。**

文件顶部有：
```cpp
struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;
```
但没有 `struct ID3D12CommandQueue;`，而第 105 行新增的 `evaluate_d3d12_queue` 用到了它：

```
error: 'ID3D12CommandQueue' has not been declared
```

我加了一行前向声明（**这只是声明，不改任何逻辑**）：
```cpp
struct ID3D12Device;
struct ID3D12CommandQueue;   // evaluate_d3d12_queue (the OpenXR layer has a queue, not a list)
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;
```

> 建议把这个补进源包，否则下次重新打包还会踩到。

---

## 七、其他照旧的处理

| 项 | 说明 |
|---|---|
| zip 反斜杠路径 | Python `zipfile` 重建目录树（`unzip` 解不对） |
| CRLF → LF | 批量 `sed -i 's/\r$//'` |
| `build_optiscaler_nr.sh` | 复用上次验证过的修补版（新包又是原始版，缺 9 类修复） |
| ImGui | v1.92.9b（软链复用） |
| ImGui Vulkan API | `PipelineInfoMain.RenderPass/Subpass/MSAASamples`（新包源码仍是旧写法） |
| MinHook / Inter 字体 / ASI 垫片 | 全部软链复用上次 |
| glslang | 系统 `glslangValidator`（apt） |

---

## 八、产物清单（双端 MD5 一致）

| 文件 | 大小 | MD5 |
|---|---|---|
| `nvngx.dll_dlssnr.dll` | 10,209,604 | `98409c8762dded63ed73390fe3493320` |
| `nvngx_dlssnr.dll` | 10,209,604 | `98409c8762dded63ed73390fe3493320` |
| `_nvngx.dll` | 10,305,042 | `33400d1d1897d0fed28959979b29bec9` |
| `dxgi-original.dll` | 724,375 | `ca58b4b5eb5e38eff8bca6545920514f` |
| `nr_present_probe.exe` | 260,503 | `8917d9d7438e4622dd1a9dfaaf7281f0` |

**Windows 侧位置**：`F:\AI\002\ofxr\out\`

---

## 九、文件位置

| 位置 | 内容 |
|---|---|
| `F:\AI\002\ofxr\out\` | 5 个产物（本次队列版） |
| `F:\AI\002\ofxr\队列evaluate构建报告.md` | 本文件 |
| `/data/biaoshu/ofxr-queue/artifacts/windows/optiscaler/` | Linux 侧产物 |
| `/data/biaoshu/ofxr-queue/build.log` | 完整构建日志 |
| `/data/biaoshu/ofxr-queue/windows/src/pe/nr_dlssnr_model.hpp.orig-dsh` | 前向声明修补前备份 |
