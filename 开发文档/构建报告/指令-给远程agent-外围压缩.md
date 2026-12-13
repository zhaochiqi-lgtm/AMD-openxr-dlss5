# 任务：启用 DLSSNR 原生外围压缩（第七次构建）

## 一句话

启用 DLSSNR 自带的 **SpatialCompression**（原生注视点特效）。它是纯几何压缩，
**不混合两张图，所以不产生任何中间色，也就不会有色带**。

**源码已全部打好补丁，你只负责构建。**

---

## 背景：为什么之前用不了

`SpatialCompression` 在 `nr_wilsjo2_flow.hpp` 里，启用条件是：

```cpp
// nr_wilsjo2_flow.hpp L496
const bool spatial = layout.active && (s.frame_reuse || !failed) && guides;
```

`guides` = `resources.motion != nullptr`。**没有运动矢量就不启用。**

而我们的 OpenXR 宿主的 `D3D12QueueFrame` 从来没传过 `motion`，所以这条路一直没通。

**现在补上了两件事：**

1. **宿主侧**（本地，已做了解释）：会用 OpenXR 的视图矩阵算出运动矢量纹理
2. **DLL 侧**（本包）：新增 `dlssnr_call_set_spatial`，让宿主能用几个数字打开它，
   不必去碰 `nr::wilsjo2::Settings`（那是 DLL 内部结构）

---

## 工作机制（供你理解，不用改）

```
原生画面 W×H
   ↓ 按 SpatialCenterX/Y 分出中心带（保持 1:1 密度）
   ↓ 外围按 SpatialWorkX/Y 压缩
压缩后 raw_w × raw_h
   ↓ 网络在 model_w × model_h 上跑（更小 → 更快）
   ↓ 输出时反向展开回 W×H
```

**每个输出像素只来自一个源像素，没有 A/B 混合，所以不会有色带。**

---

## 你会收到

`dlssnr-src-spatial.zip`（5.3 MB）。

**已含全部补丁：ACO + queue evaluate + subrect + feather + spatial compression。**

---

## 第 1 步：环境 / 第 2 步：解压

```bash
mkdir -p ~/ofxr-spatial && cd ~/ofxr-spatial
unzip -q /path/to/dlssnr-src-spatial.zip
ls          # windows/ toolchain/
```

---

## 第 3 步：源码已预打补丁，**不要改任何代码**

本次新增（已应用）：

| 文件 | 改动 |
|---|---|
| `nr_pe_session.hpp` | `Session::set_spatial_compression(bool, float, float, float, float)` 声明 |
| `nr_pe_session.cpp` | `Impl` 加 `spatial_on` / `spatial_centre[2]` / `spatial_work[2]` / `spatial_offset[2]` / `spatial_shift[2]`；`set_spatial_compression` 实现；`run_d3d12_queue` 里当 `spatial_on` 时构造 `Wilsjo2Frame` 并接到 `r.wilsjo2`；**`run_after` 的 wilsjo2 分支里用 `neutral_motion` 生成一张清零的 R16G16 场，让 `guides` 为真**（宿主没有运动矢量，这是 RenoDX 的 neutral guides，不是伪造） |
| `nr_dlssnr_forwarder.cpp` | 新导出 `dlssnr_call_set_spatial(int enabled, float centreX, float centreY, float workX, float workY)` |

**关键点**：`spatial_settings` 和 `spatial_frame` 是 `run_d3d12_queue` 的局部变量，
`run_after` 同步消费，指针有效。不要把它们改成静态或堆分配。

---

## 第 4 步：依赖（同前）

```bash
cd ~/ofxr-spatial
mkdir -p artifacts/ref/DLSS5-Feeder/external
git clone --depth 1 https://github.com/TsudaKageyu/minhook.git artifacts/ref/DLSS5-Feeder/external/minhook
git clone --depth 1 https://github.com/ocornut/imgui.git toolchain/imgui-nr
```

继续复用你那份修补过的 `build_optiscaler_nr.sh`，以及 `nr_pe_menu_vk.inl` 的 ImGui 适配。

---

## 第 5 步：构建

```bash
cd ~/ofxr-spatial
chmod +x windows/build/build_optiscaler_nr.sh
bash windows/build/build_optiscaler_nr.sh artifacts/windows/optiscaler 2>&1 | tee build.log
```

---

## 第 6 步：验证

```bash
cd ~/ofxr-spatial/artifacts/windows/optiscaler

# 1) 导出数量（应为 30：29 + 新增的 set_spatial）
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep -o 'dlssnr_[A-Za-z0-9_]*' | sort -u | wc -l

# 2) 新导出存在
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep dlssnr_call_set_spatial

# 3) 外围压缩的日志字符串在
strings -a nvngx.dll_dlssnr.dll | grep -c "peripheral compression"

# 4) 大小与校验
ls -l nvngx.dll_dlssnr.dll
md5sum nvngx.dll_dlssnr.dll
```

第 2 条必须出现 `dlssnr_call_set_spatial`，第 3 条必须 ≥ 1。

### 交付

```bash
cp nvngx.dll_dlssnr.dll /mnt/z/AI/002/ofxr/out/
```

**请把 1、2、3、4 的输出贴回来。**

---

## 必须保留的导出

```
dlssnr_call_create
dlssnr_call_evaluate_v2
dlssnr_call_release
dlssnr_call_set_extras
dlssnr_call_evaluate_queue     ← 参数：…, int rectH, ID3D12Resource* mask, int maskState
dlssnr_call_set_spatial        ← 本次新增
```

---

## 构建失败时

| 现象 | 原因 | 处理 |
|---|---|---|
| `nr::wilsjo2::Settings` 未声明 | 头文件顺序 | 告诉我 |
| `Session::Wilsjo2Frame` 不可见 | 它在 `Session` 里是 public | 告诉我 |
| `with_d3d12_session` 未声明 | 在 `nr_dlssnr_model.hpp` | 告诉我 |
| 其余 | — | 贴 build.log |

---

## 补充说明：运动矢量从哪来

`SpatialCompression` 的启用条件里有 `guides`（`resources.motion != nullptr`），而 OpenXR
宿主**没有引擎运动矢量** —— 游戏是 UE5 自己渲染的，不通过 OpenXR 暴露 motion/depth。

DLL 里已有 `Impl::neutral_motion()`，它建一张 `R16G16_SFLOAT` 的清零纹理并清一次。
这就是 RenoDX 的 **neutral guides**（`NRPresentGuides` 语义）：不是"伪造的运动"，而是
「这一帧没有可用的运动信息」的正式表达，flow 会据此跳过历史累积。

本次补丁在 wilsjo2 分支里：

```cpp
ColourFrame neutral{};
const bool spatial_wanted = resources.wilsjo2->settings != nullptr &&
                            resources.wilsjo2->settings->spatial;
const bool guides = resources.motion != nullptr ||
                    (spatial_wanted && s.neutral_motion(cmd, target.width, target.height, &neutral));
...
if (neutral.image != VK_NULL_HANDLE) {
    engine.motion = neutral;   // record_wilsjo2 读这个
}
```

**注意**：`neutral.image` 必须是 `VK_NULL_HANDLE` 才跳过，不要改成判 `width`。

---

## 宿主侧会调用：

```cpp
dlssnr_call_set_spatial(1, 50.0f, 45.0f, 85.0f, 85.0f);
//                      开  中心X  中心Y  工作X  工作Y
```

含义：中心 50%/45% 保持全密度，外围压缩到 85%。网络工作尺寸约为原来的
`0.85 × 0.85 = 72%`，性能也会提升。
