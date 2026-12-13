# Subrect 子区域支持构建报告

> 构建时间：2026-11-30 00:34 (Asia/Shanghai)
> 执行机器：`zhaochiqi@192.168.1.222`（Ubuntu 24.04.5 LTS）
> 工作目录：**`/data/biaoshu/ofxr-subrect`**（500G SSD `/dev/sda1`，不在系统盘）
> 产物回传：`F:\AI\002\ofxr\out\`

---

## 一、结果：✅ 成功

```
vulkan entry points resolved at run time: 119

built in /data/biaoshu/ofxr-subrect/artifacts/windows/optiscaler:
  nvngx.dll_dlssnr.dll     10210632 bytes
  nvngx_dlssnr.dll         10210632 bytes
  _nvngx.dll               10306070 bytes
  dxgi-original.dll          724375 bytes
  nr_present_probe.exe       260503 bytes

forwarder exports (dlssnr_*): 29
core exports (NVSDK_NGX_*): 50
```

---

## 二、第 6 步验证

### 1) 新导出

```
	[   3] dlssnr_call_evaluate_queue
```

> ⚠️ `objdump -p` 的导出表**只列名字，不列参数**，所以这里看不到 21 个参数。
> 签名验证见 §三。

### 2) 导出总数

```
29
```
✅ 与上次一致（28 + evaluate_queue = 29）

完整列表：
```
dlssnr_call_create          dlssnr_call_error           dlssnr_call_evaluate
dlssnr_call_evaluate_queue  dlssnr_call_evaluate_v2     dlssnr_call_last_create
dlssnr_call_last_init       dlssnr_call_probe_float     dlssnr_call_release
dlssnr_call_set_extras      dlssnr_call_set_float_slot  dlssnr_d3d11_create
dlssnr_d3d11_init           dlssnr_d3d11_last_create    dlssnr_d3d11_last_init
dlssnr_d3d11_probe          dlssnr_d3d11_release        dlssnr_d3d11_requirements
dlssnr_last_ratio_result    dlssnr_last_ratio_stage     dlssnr_query_scaling_ratio
dlssnr_vk_create            dlssnr_vk_evaluate          dlssnr_vk_evaluate_v2
dlssnr_vk_init              dlssnr_vk_last_create       dlssnr_vk_last_init
dlssnr_vk_probe             dlssnr_vk_release
```

### 3) `strings | grep -c "target_subrect"` → **0**

⚠️ **这个判据不成立**：`target_subrect` 是 **C++ 成员名**，编译后只存在于
调试信息（`.debug_*` 段）里，**不产生运行时字符串**。用它判断代码是否编进去是无效的。

我做了符号级的硬验证（见 §三），确认 subrect 代码确实在二进制里。

### 4) 大小与 MD5

```
-rwxr-xr-x 1 zhaochiqi zhaochiqi 10210632 Nov 30 00:34 nvngx.dll_dlssnr.dll
8f0c3fe10be7c158ad6d9d2a0c0d4977  nvngx.dll_dlssnr.dll
```

| 版本 | 大小 | 相对上一版 |
|---|---|---|
| 初版 | 10,207,387 | — |
| ACO | 10,208,368 | +981 |
| 队列 | 10,209,604 | +1,236 |
| **Subrect** | **10,210,632** | **+1,028** |

---

## 三、Subrect 代码存在的硬证据

### 3.1 导出签名（21 参数，末尾 4 个 rect）

`forwarder.o` 的未定义符号：
```
U nr::dlssnr::evaluate_d3d12_queue(ID3D12Device*, ID3D12CommandQueue*, nr::dlssnr::Feature*,
  void*, ID3D12Resource*, ID3D12Resource*, unsigned int, unsigned int, int,
  nr::dlssnr::Controls6 const&, float, float, int, int, int, int)
                                                                 ↑↑↑↑ 四个 int = rect
```

DLL 内定义：
```
T nr::dlssnr::evaluate_d3d12_queue(ID3D12Device*, ID3D12CommandQueue*, nr::dlssnr::Feature*,
  void*, ID3D12Resource*, ID3D12Resource*, unsigned int, unsigned int, int,
  nr::dlssnr::Controls6 const&, float, float, int, int, int, int)
```

### 3.2 `session.o` 里的 subrect 符号

```
t nr::pe::(anonymous namespace)::apply_guide_subrect(
    nr::ColourFrame*, nr::pe::Session::Subrect const&, char const*, unsigned int*, unsigned int*)
b ...apply_guide_subrect(...)::noted
b ...apply_guide_subrect(...)::outside
```

### 3.3 源码逻辑核对（4 处关键点全部在位）

| 位置 | 内容 | 状态 |
|---|---|---|
| `nr_pe_session.hpp:104` | `struct Subrect { uint32_t x{}, y{}, width{}, height{}; };` | ✅ |
| `nr_pe_session.hpp:251` | `D3D12QueueFrame` 里 `Subrect target_subrect{};` | ✅ |
| `nr_pe_session.cpp:1468` | `Impl` 里 `Subrect frame_subrect{};` | ✅ |
| `nr_pe_session.cpp:4718` | `run_d3d12_queue` 设置 `s.frame_subrect = f.target_subrect;` | ✅ |
| `nr_pe_session.cpp:4740` | 结束时清零 `s.frame_subrect = {};` | ✅ |
| `nr_pe_session.cpp:3726` | `lookup12`：`twin_w/twin_h` 用矩形尺寸 | ✅ |
| `nr_pe_session.cpp:3776` | `bridge_finish` 拷入：`CopyTextureRegion` + `box` | ✅ |
| `nr_pe_session.cpp:3891` | `bridge_finish` 写回：带 `u.twin->width == cut.width` 保护 | ✅ |

### 3.4 关键实现片段

**lookup12（twin 按矩形建）**
```cpp
const Subrect sub = frame_subrect;
const uint32_t twin_w = (sub.width && sub.height) ? sub.width : uint32_t(d.Width);
const uint32_t twin_h = (sub.width && sub.height) ? sub.height : d.Height;
```

**bridge_finish 拷入（带 box）**
```cpp
const Subrect cut = frame_subrect;
if (cut.width && cut.height) {
    D3D12_BOX box{};
    box.left = cut.x; box.top = cut.y; box.front = 0;
    box.right = cut.x + cut.width; box.bottom = cut.y + cut.height; box.back = 1;
    rec.list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
} else {
    rec.list->CopyResource(tw, r);
}
```

**bridge_finish 写回（带保护，只作用于 target）**
```cpp
// Only the frame target carries the subrect; guides keep their whole-resource copies.
const Subrect cut = frame_subrect;
const bool restricted = cut.width && cut.height && u.twin->width == cut.width &&
                        u.twin->height == cut.height;
if (restricted) {
    D3D12_BOX box{};
    box.left = 0; box.top = 0; box.front = 0;
    box.right = cut.width; box.bottom = cut.height; box.back = 1;
    rec.list->CopyTextureRegion(&dst, cut.x, cut.y, 0, &src, &box);
} else {
    rec.list->CopyResource(u.resource, tw);
}
```

---

## 四、5 个必须保留的导出

| 符号 | 状态 |
|---|---|
| `dlssnr_call_create` | ✅ |
| `dlssnr_call_evaluate_v2` | ✅ |
| `dlssnr_call_release` | ✅ |
| `dlssnr_call_set_extras` | ✅ |
| `dlssnr_call_evaluate_queue` | ✅（签名已扩为 21 参数） |

---

## 五、源包核验（第 3 步）

| 文件 | 改动 | 状态 |
|---|---|---|
| `nr_pe_session.hpp` | `Subrect` 结构 + `D3D12QueueFrame::target_subrect` | ✅ |
| `nr_pe_session.cpp` | `Impl::frame_subrect` + 设置/清零 + lookup12 + bridge_finish×2 | ✅ |
| `nr_dlssnr_model.hpp` | `evaluate_d3d12_queue` 加 4 个 rect 参数 | ✅ |
| `nr_dlssnr_model.cpp` | 实现同步 + 构造 `frame.target_subrect` | ✅ |
| `nr_dlssnr_forwarder.cpp` | 导出签名加 `rectX/rectY/rectW/rectH` | ✅ |
| （上次）ACO `configure_network` | DllMain 里调用 | ✅ |
| （上次）`dlssnr_call_evaluate_queue` | 队列级入口 | ✅ |

---

## 六、本次额外需要修的两处（源包疏漏）

### 6.1 `nr_dlssnr_model.hpp` 又缺 `ID3D12CommandQueue` 前向声明

和上次完全一样的问题。文件顶部只有：
```cpp
struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;
```
缺 `struct ID3D12CommandQueue;`，而 `evaluate_d3d12_queue` 用到它。

我补了一行（纯声明）：
```cpp
struct ID3D12CommandQueue;   // evaluate_d3d12_queue (the OpenXR layer has a queue, not a list)
```

> ⚠️ **这是第二次出现**。建议把这一行固化进源包模板，否则每次重新打包都会踩。

### 6.2 ImGui Vulkan `PipelineInfoMain` API 适配

`nr_pe_menu_vk.inl` 又是旧写法（`init.RenderPass` / `init.MSAASamples`），
ImGui 1.92.9b 已改为 `init.PipelineInfoMain.*`。按上次同样方式补。

---

## 七、其他照旧

| 项 | 说明 |
|---|---|
| zip 反斜杠路径 | Python `zipfile` 重建目录树 |
| CRLF → LF | 批量转换 |
| `build_optiscaler_nr.sh` | 复用上次验证过的修补版（新包仍是原始版） |
| ImGui / MinHook / 字体 / ASI 垫片 | 软链复用 `/data/biaoshu/ofxr-build` |

---

## 八、产物清单（双端 MD5 一致）

| 文件 | 大小 | MD5 |
|---|---|---|
| `nvngx.dll_dlssnr.dll` | 10,210,632 | `8f0c3fe10be7c158ad6d9d2a0c0d4977` |
| `nvngx_dlssnr.dll` | 10,210,632 | `8f0c3fe10be7c158ad6d9d2a0c0d4977` |
| `_nvngx.dll` | 10,306,070 | `79b2f5681db28e4c96eae244c4895aff` |
| `dxgi-original.dll` | 724,375 | `3dd630b9260321fbf5c8f2bf9655b9b3` |
| `nr_present_probe.exe` | 260,503 | `717cae8f703a1ab4e718071ae59ab4c1` |

**Windows 侧位置**：`F:\AI\002\ofxr\out\`

---

## 九、文件位置

| 位置 | 内容 |
|---|---|
| `F:\AI\002\ofxr\out\` | 5 个产物（subrect 版） |
| `F:\AI\002\ofxr\Subrect构建报告.md` | 本文件 |
| `/data/biaoshu/ofxr-subrect/artifacts/windows/optiscaler/` | Linux 侧产物 |
| `/data/biaoshu/ofxr-subrect/build.log` | 完整构建日志 |
