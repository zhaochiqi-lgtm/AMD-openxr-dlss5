# 任务：给 DLSSNR 加羽化遮罩（第五次构建）

## 一句话

让 `dlssnr_call_evaluate_queue` 多接一个**羽化遮罩**参数，网络按遮罩的 R 通道把结果和原图混合，
消除固定注视点方形裁剪的硬边界。

**源码已全部打好补丁，你只负责构建。**

---

## 背景

宿主是 OpenXR API layer，用固定注视点：网络只跑眼睛中心 1600×1600 的方形，
外围保持游戏原画面。方形边界能看出清晰度突变，所以要在边界做渐变。

DLSSNR 本身就有这个机制：**`ControlMask`**。

```cpp
// nr_runtime.hpp
struct ControlMaskConfig {
    uint32_t width{}, height{};   // 遮罩纹理尺寸；两个 0 表示不启用
};
struct ControlMaskFrame {
    ColourFrame texture;          // 线性 RGBA32F，TRANSFER_SRC
    uint32_t x{}, y{}, width{}, height{};
};
// R masks the NR1 edit before application strength
```

`record_all` 里 `if (mask)` 会把遮罩拷进 `mask_image`，并关掉自动蒙版、把 intensity 设为 1，
由网络内部按 R 通道混合 —— **零额外拷贝、零额外等待**。

之前查过：VaM 用的是 `ControlMaskConfig{}`（空），所以 VaM 其实**没有**羽化。
这是为 OpenXR 宿主新加的能力。

---

## 你会收到

`dlssnr-src-feather.zip`（5.3 MB），结构同前几次。

**已含全部补丁：ACO + queue evaluate + subrect + 本次羽化。**

---

## 第 1 步：环境 / 第 2 步：解压

```bash
mkdir -p ~/ofxr-feather && cd ~/ofxr-feather
unzip -q /path/to/dlssnr-src-feather.zip
ls          # windows/ toolchain/
```

---

## 第 3 步：源码已预打补丁，**不要改任何代码**

本次改动（已应用，供你核对）：

| 文件 | 改动 |
|---|---|
| `nr_pe_session.hpp` | `D3D12QueueFrame` 加 `ID3D12Resource* mask` + `mask_state`；`EngineResources` 加同样两个；`Session::set_feather_mask(uint32_t)` 声明 |
| `nr_pe_session.cpp` | `Impl` 加 `feather_side`；`control_mask_config()` 把 `feather_side` 变成 `ControlMaskConfig`；**4 处 `make_unique<Runtime>(..., ControlMaskConfig{}, ...)` 改成 `control_mask_config()`**；`run_after` 里构造 `ControlMaskFrame` 并调 `record_engine_masked`；`run_d3d12_queue` 把 `f.mask` 传进 `EngineResources` |
| `nr_runtime.hpp` | 新增 `Runtime::record_engine_masked(cmd, frame, controls, mask)` |
| `nr_runtime.cpp` | 它的实现（转调 `record_all` 并传 mask） |
| `nr_dlssnr_model.hpp/cpp` | `evaluate_d3d12_queue` 加 `ID3D12Resource* mask, int mask_state` 参数 |
| `nr_dlssnr_forwarder.cpp` | `dlssnr_call_evaluate_queue` 导出同步 |

**关键点**：`ControlMaskConfig` 的尺寸必须在 Runtime 构建时确定，所以 `set_feather_mask()`
要在**第一帧之前**调用。宿主会这么做。

---

## 第 4 步：依赖（同前）

```bash
cd ~/ofxr-feather
mkdir -p artifacts/ref/DLSS5-Feeder/external
git clone --depth 1 https://github.com/TsudaKageyu/minhook.git artifacts/ref/DLSS5-Feeder/external/minhook
git clone --depth 1 https://github.com/ocornut/imgui.git toolchain/imgui-nr
```

**继续复用上次那份修补过的 `build_optiscaler_nr.sh`**（原始版缺 9 类修复）。

---

## 第 5 步：构建

```bash
cd ~/ofxr-feather
chmod +x windows/build/build_optiscaler_nr.sh
bash windows/build/build_optiscaler_nr.sh artifacts/windows/optiscaler 2>&1 | tee build.log
```

---

## 第 6 步：验证

```bash
cd ~/ofxr-feather/artifacts/windows/optiscaler

# 1) 导出仍在（29 个）
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep -o 'dlssnr_[A-Za-z0-9_]*' | sort -u | wc -l

# 2) 羽化相关符号被链接进来
x86_64-w64-mingw32-objdump -C -p nvngx.dll_dlssnr.dll 2>/dev/null | grep -c "record_engine_masked" || true
strings -a nvngx.dll_dlssnr.dll | grep -c "the feather mask was unusable"

# 3) 大小与校验
ls -l nvngx.dll_dlssnr.dll
md5sum nvngx.dll_dlssnr.dll
```

第 2 条第二个命令能搜到 `the feather mask was unusable` 就说明新代码进了二进制。

### 交付

```bash
cp nvngx.dll_dlssnr.dll /mnt/z/AI/002/ofxr/out/
```

**请把 1、2、3 的输出贴回来。**

---

## 必须保留的 5 个导出

```
dlssnr_call_create
dlssnr_call_evaluate_v2
dlssnr_call_release
dlssnr_call_set_extras
dlssnr_call_evaluate_queue     ← 参数又多了 2 个：ID3D12Resource* mask, int mask_state
```

---

## 构建失败时

| 现象 | 原因 | 处理 |
|---|---|---|
| `control_mask_config` 未声明 | Impl 声明漏了 | 告诉我，我重发包 |
| `record_engine_masked` 未声明 | `nr_runtime.hpp` 漏了 | 同上 |
| `ControlMaskConfig` 未声明 | 头文件顺序 | 告诉我 |
| 其余 | — | 贴 build.log |

---

## 补充说明

**宿主的遮罩长什么样**：`1600×1600` 线性 RGBA32F，R 通道从中心的 1.0 渐降到边缘的 0.0，
带宽可调（默认 64 像素）。宿主每帧把它作为 `D3D12QueueFrame::mask` 传进来，
状态是 `COPY_SOURCE`。

**改动风险**：中等但都是**加法**。`feather_side == 0` 时 `ControlMaskConfig` 全 0，
运行时和之前完全一样。所有现有调用方不受影响。
