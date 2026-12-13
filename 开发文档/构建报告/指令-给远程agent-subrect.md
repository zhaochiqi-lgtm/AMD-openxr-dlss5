# 任务：给 `D3D12QueueFrame` 加 colour 子区域支持（第三次构建）

## 一句话

让 `Session::run_d3d12_queue` 的 `target` 可以只处理**纹理里的一块矩形**，而不是整张。
这样宿主（OpenXR API layer）把一只眼的矩形交给它，网络的 twin 只做该矩形的拷贝和写回。

**改动集中在 `nr_pe_session.hpp` / `nr_pe_session.cpp` 两个文件，约 60 行。**

---

## 为什么需要（背景）

宿主是 OpenXR API layer，在 `xrReleaseSwapchainImage` 里跑 NR。它能拿到：

- 纹理（`ID3D12Resource*`），尺寸 **5400×2720**
- 游戏队列（`ID3D12CommandQueue*`）

而这 5400×2720 是**双眼合并**的：左眼 `2700×2720` 在 `(0,0)`，右眼在 `(2700,0)`。

`run_d3d12_queue` 现在的 `target` 是整张资源，`lookup12` 用
`d.Width` / `d.Height` 建 twin、`CopyResource` 整张拷贝、`bridge_finish` 整张写回。
结果有两个问题：

1. **正确性**：网络把左右眼当成一张图，空间算子跨接缝计算。
2. **性能**：网络按 5400×2720 建，太大。实测整张处理能跑，但用户明确要求按眼切分后裁剪。

宿主侧试过自己做 staging 拷贝（CopyTextureRegion 到 2700×2720 纹理，跑完再拷回），
**帧率掉到 0.x**——每帧两只眼各两次 GPU 同步等待，全部阻塞渲染线程。不可接受。

**所以必须让 DLL 自己支持子区域。**

---

## 你会收到

压缩包 **`dlssnr-src-subrect.zip`**，与上次同结构。

**源码已打好全部补丁**（ACO + queue evaluate + 本次 subrect），**不要改任何代码**，直接构建。

---

## 第 1 步：环境 / 第 2 步：解压

同上次，复用依赖：

```bash
mkdir -p ~/ofxr-subrect && cd ~/ofxr-subrect
unzip -q /path/to/dlssnr-src-subrect.zip
ls          # windows/ 和 toolchain/
```

---

## 第 3 步：源码已经打好补丁，**不要改任何代码**

压缩包里的源码**已经包含本次全部改动**，我这边改好并核对过：

| 文件 | 改动 |
|---|---|
| `nr_pe_session.hpp` | `D3D12QueueFrame` 加 `Subrect target_subrect{};` |
| `nr_pe_session.cpp` | `Impl` 加 `Subrect frame_subrect{};`；`run_d3d12_queue` 设置/清零；`lookup12` 用 subrect 算 twin 尺寸并 `CopyTextureRegion` 拷入；`bridge_finish` 用 `CopyTextureRegion` 写回（带 `u.twin->width == cut.width` 保护，只作用于 target，不影响 guides） |
| `nr_dlssnr_model.hpp` | `evaluate_d3d12_queue` 声明加 `int rect_x, int rect_y, int rect_w, int rect_h` |
| `nr_dlssnr_model.cpp` | 实现同步；构造 `frame.target_subrect` |
| `nr_dlssnr_forwarder.cpp` | `dlssnr_call_evaluate_queue` 导出签名加四个 rect 参数 |

另外两份**上次的补丁也都在**（不用再动）：

- `DllMain` 里的 `nr::pe::configure_network(...)`（ACO 修复）
- `dlssnr_call_evaluate_queue` 本身（队列级入口）

**你只需要解压、补依赖、构建。**

---

## 第 4 步：依赖（同上次）

```bash
cd ~/ofxr-subrect
mkdir -p artifacts/ref/DLSS5-Feeder/external
git clone --depth 1 https://github.com/TsudaKageyu/minhook.git artifacts/ref/DLSS5-Feeder/external/minhook
git clone --depth 1 https://github.com/ocornut/imgui.git toolchain/imgui-nr
```

上次修补过的 `build_optiscaler_nr.sh` 继续复用；`nr_pe_menu_vk.inl` 的 ImGui
`PipelineInfoMain` 适配也照上次补。

---

## 第 5 步：构建

```bash
cd ~/ofxr-subrect
chmod +x windows/build/build_optiscaler_nr.sh
bash windows/build/build_optiscaler_nr.sh artifacts/windows/optiscaler 2>&1 | tee build.log
```

---

## 第 6 步：验证

```bash
cd ~/ofxr-subrect/artifacts/windows/optiscaler

# 1) 新导出的完整签名（应能看到 20 个参数，最后四个是 rect_*）
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep dlssnr_call_evaluate_queue

# 2) 导出总数（应仍是 29 个）
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep -o 'dlssnr_[A-Za-z0-9_]*' | sort -u | wc -l

# 3) 确认 subrect 代码在二进制里
strings -a nvngx.dll_dlssnr.dll | grep -c "target_subrect"

# 4) 大小与校验
ls -l nvngx.dll_dlssnr.dll
md5sum nvngx.dll_dlssnr.dll
```

### 交付

```bash
cp nvngx.dll_dlssnr.dll /mnt/z/AI/002/ofxr/out/
```

**请把 1、2、4 的输出贴回来。**

---

## 必须保留的 5 个导出

```
dlssnr_call_create
dlssnr_call_evaluate_v2
dlssnr_call_release
dlssnr_call_set_extras
dlssnr_call_evaluate_queue     ← 本次签名变了，多了四个 rect 参数
```

`dlssnr_call_evaluate_queue` 的参数从 17 个变成 21 个。**宿主会同步改，旧版本不再兼容没关系。**

---

## 构建失败时

| 现象 | 原因 | 处理 |
|---|---|---|
| `Subrect` 未声明（在 `D3D12QueueFrame` 里） | 定义在该结构之后 | 把 `struct Subrect {...}` 提到 `class Session` 之前 |
| `frame_subrect` 未声明 | 漏了 3.3 | 检查 `Impl` 里有没有加 |
| `twin_for` 参数不匹配 | 3.5 没改全 | 确认三个实参都换成 `twin_w, twin_h` |
| 其余同上次 | — | 贴 build.log |

---

## 补充说明

**改动风险**：中等，但都是**加法**——`target_subrect` 默认是 0，走原来的
`CopyResource` 整张路径。所有现有调用者（ReShade 等）行为不变。

**预期效果**：宿主传 `rect = (0,0,2700,2720)` 时：

- twin 变成 2700×2720（而不是 5400×2720）
- 拷入 / 写回只碰这块矩形
- 网络按 2700×2720 建

之后再做固定注视点裁剪，只需把 `rect` 缩成中心方形（如 1600×1600）。
