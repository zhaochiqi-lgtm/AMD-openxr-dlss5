# 方案 A：边缘软化（Edge Softening）

> 状态：**已实现、部署并通过实机验收**（v10-soften，2026-12-01）。见 `build\边缘软化构建报告.md`
> 基线：`v4-subrect`（`8F0C3FE1` / 10,210,632 字节）→ 实装：`v10-soften`（`0E4E6600` / 10,225,708 字节）
> 目标：消除裁剪矩形边界处的明暗阶跃

---

## 一、问题定义

### 现象

`v4-subrect` 把 1600×1600 的裁剪区做 DLSSNR 重渲染后，用 `CopyTextureRegion` **硬覆盖**回 swapchain。裁剪区内外来自两条不同的渲染路径，亮度不一致。

### 实测数据

对两张实测截图（排除 6px 黑边）做逐列亮度统计：

| 指标 | 图 1 | 图 2 |
|---|---|---|
| 左侧（原始）均值 | 250.31 | 250.59 |
| 右侧（DLSS）均值 | 255.00 | 255.00 |
| **阶跃** | **+4.69 LSB（1.87%）** | **+4.41 LSB（1.76%）** |
| 逐行跳变 std | 0.386 | 0.318 |
| 逐行跳变范围 | [+2.67, +4.00] | [+2.00, +3.67] |

**结论：这是一个恒定、均匀、竖直的约 4.5 LSB 阶跃。** 无空间变化、无 1px 细线。

### 为什么可见

- 接缝位于视野边缘（外包），那里 **M 通路（亮度对比）敏感度高、P 通路（空间分辨率）急剧衰减**
- 外周看不见细节差异，但**对低频亮度阶跃极其敏感**
- 4.5 LSB 在接近白的区域（250–255）恰好跨过多个 8-bit 量化级

---

## 二、方案原理

在 DLSS 结果写回 swapchain **之前**，把「原始像素」与「DLSS 像素」按到矩形边界的距离做加权混合：

```
w(d) = smoothstep(0, 1, d / band)
d    = min(到四条边的距离)
out  = lerp(orig, dlss, w)
```

### 关键性质

| 位置 | `w` | 输出 | 效果 |
|---|---|---|---|
| `d = 0`（矩形最外一圈） | **0** | 完全等于原图 | 与矩形外像素**逐位相同**，边界处不可能有跳变 |
| `d = band` | 1 | 完全等于 DLSS | 内部不受影响 |
| `0 < d < band` | 0→1 | 平滑过渡 | 边缘软化 |

**`d = 0` 处 `w` 严格为 0 是这套方案的数学保证**——不是"接近"，是"恒等"。

### 带宽计算

8-bit 量化下，羽化带内每 `band / ΔLSB` 像素跳一级。要让人眼无法分辨：

| 带宽 | 每级色阶间隔（Δ=4.5 LSB） | 观感 |
|---|---|---|
| 64 px | 14 px | 能数出条纹 |
| 160 px | 36 px | 仔细看有色带 |
| **320 px** | **71 px** | **基本平滑** ✅ |
| 480 px | 107 px | 很平滑，但 DLSS 有效区缩到 640×640 |

**建议 `band = 320`（= 1600 的 20%）**，中心 960×960 保持 100% DLSS。

---

## 三、插入点

### 为什么必须放在 DLL 内部

| 候选位置 | 可行性 |
|---|---|
| **DLL 内 `run_d3d12_queue` / `bridge_finish`** | ✅ 复用 DLL 自己的 list 与 queue，不新增提交 |
| 宿主层 PS 合成（RTV） | ❌ 与 DLL 共用队列 → 宿主 fence 不推进 → 槽位耗尽（已实测） |
| 宿主层 compute | ❌ swapchain `B8G8R8A8_UNORM_SRGB` 不支持 UAV → 设备移除（已实测） |
| DLL 的 `ControlMask` | ❌ `mask_pre_fp32.spv` / `runtime_control_mask.spv` 缺失（已实测） |

### 精确位置

**`bridge_finish()`（`nr_pe_session.cpp:3859`）的 `restricted` 分支，在 `CopyTextureRegion` 之前。**

```cpp
// 现状（nr_pe_session.cpp:3891 附近）
if (restricted) {
    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = u.resource;              // swapchain
    ...
    rec.list->CopyTextureRegion(&dst, cut.x, cut.y, 0, &src, &box);   // ← 硬覆盖
}
```

**改为：**

```cpp
if (restricted) {
    // 1. 混合：orig + twin → blend
    blend_pass(rec.list, orig_tex, tw, blend_tex, cut.width, cut.height, band);

    // 2. 拷 blend 回 swapchain
    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = u.resource;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = blend_tex;              // ← 换成 blend
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;
    D3D12_BOX box{};
    box.left = 0; box.top = 0; box.front = 0;
    box.right = cut.width; box.bottom = cut.height; box.back = 1;
    rec.list->CopyTextureRegion(&dst, cut.x, cut.y, 0, &src, &box);
}
```

### `orig` 的采集时机

**在 `run_d3d12_queue()`（`nr_pe_session.cpp:4694`）里，`run_after` 调用之前：**

```cpp
s.frame_subrect = f.target_subrect;

// ★ 新增：存一份原始像素
if (f.target_subrect.width && f.target_subrect.height) {
    s.ensure_orig_tex(f.device, f.target_subrect.width, f.target_subrect.height);

    std::vector<D3D12_RESOURCE_BARRIER> b;
    add_transition(b, f.target, f.target_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    flush_barriers(list, b);

    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = s.orig_tex;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = f.target;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;
    D3D12_BOX box{};
    box.left = f.target_subrect.x; box.top = f.target_subrect.y; box.front = 0;
    box.right = f.target_subrect.x + f.target_subrect.width;
    box.bottom = f.target_subrect.y + f.target_subrect.height; box.back = 1;
    list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);

    b.clear();
    add_transition(b, f.target, D3D12_RESOURCE_STATE_COPY_SOURCE, f.target_state);
    flush_barriers(list, b);
}

const bool ran = f.renodx ? ... : run_after(...);
```

---

## 四、资源

### 不能用 `create_d3d12()`

`nr_pe_bridge.cpp:562` 的 `Device::create_d3d12()` 创建的是**与 Vulkan 共享**的纹理：

```cpp
desc.Flags = storage ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
```

`ALLOW_UNORDERED_ACCESS` 与 `ALLOW_RENDER_TARGET` **互斥**，所以 `blend` 不能复用这个函数。

### 需要的两张纹理

| 名称 | 尺寸 | 格式 | Flags | 用途 |
|---|---|---|---|---|
| `orig` | subrect 宽×高 | `B8G8R8A8_UNORM` | `NONE` | 保存原始像素 |
| `blend` | subrect 宽×高 | `B8G8R8A8_UNORM` | `ALLOW_RENDER_TARGET` | 混合结果 |

```cpp
bool Session::Impl::ensure_blend_tex(ID3D12Device* device, uint32_t w, uint32_t h) {
    if (blend_tex && blend_w == w && blend_h == h) return true;
    if (blend_tex) { blend_tex->Release(); blend_tex = nullptr; }

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = w; desc.Height = h;
    desc.DepthOrArraySize = 1; desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

    HRESULT hr = device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&blend_tex));
    if (FAILED(hr)) return false;

    blend_w = w; blend_h = h;
    return true;
}
```

`orig` 同理，但 `desc.Flags = D3D12_RESOURCE_FLAG_NONE`，初始状态 `D3D12_RESOURCE_STATE_COMMON`。

### 显存

1600×1600×4 B × 2 = **20.5 MB**。

---

## 五、混合 Pass

### 管线状态

| 项 | 值 |
|---|---|
| 顶点 | 全屏三角形（`SV_VertexID` 生成，无顶点缓冲） |
| 像素 | 见下 |
| RTV 格式 | `B8G8R8A8_UNORM` |
| 深度 | 无 |
| 采样 | 1:1 点采样（`Load`，不插值） |
| 混合 | 关闭（PS 自己输出最终值） |

### Shader

```hlsl
Texture2D<float4> Orig : register(t0);
Texture2D<float4> Dlss : register(t1);

cbuffer Params : register(b0) {
    float bandPx;
    float width;
    float height;
    float pad;
};

float4 main(float4 sp : SV_Position) : SV_Target {
    float dx = min(sp.x, width  - 1.0 - sp.x);
    float dy = min(sp.y, height - 1.0 - sp.y);
    float d  = min(dx, dy);

    float w = saturate(d / bandPx);
    w = w * w * (3.0 - 2.0 * w);          // smoothstep

    float4 o = Orig.Load(int3(sp.xy, 0));
    float4 g = Dlss.Load(int3(sp.xy, 0));
    return lerp(o, g, w);
}
```

### 资源屏障序列

| 阶段 | 资源 | 转换 |
|---|---|---|
| 混合前 | `orig` | `COPY_DEST`（run_d3d12_queue 留下）→ `PIXEL_SHADER_RESOURCE` |
| 混合前 | `twin` | 网络留下的状态 → `PIXEL_SHADER_RESOURCE` |
| 混合前 | `blend` | `COMMON` → `RENDER_TARGET` |
| 混合后 | `blend` | `RENDER_TARGET` → `COPY_SOURCE` |
| 拷回后 | `blend` | `COPY_SOURCE` → `COMMON` |

---

## 六、为什么用编码域而非线性域

前几轮分析曾建议"必须线性光"，但那是针对**改变颜色**的场景（避免色相偏移）。

本方案是**纯亮度接缝、同一色相**，且数值在 250–255 的接近白区。sRGB 曲线在这段近似线性，两种做法视觉几乎无差；而**编码域混合少两次转换**，不会引入新的编码错误。

**对这个具体目标，编码域更稳。**

### 何时加抖动

如果带宽 320px 后仍能看到色带（8-bit 量化残留），在最后一步加 ±1 LSB 三角分布抖动：

```hlsl
float n = (frac(sin(dot(sp.xy, float2(12.9898, 78.233))) * 43758.5453) - 0.5) * 2.0;
out = saturate(out + n / 255.0);
```

**抖动必须放在 `linear → sRGB → 8bit` 之后**，放前面会被重新量化掉。

---

## 七、性能

| 项 | 数值 |
|---|---|
| 新增显存 | 20.5 MB |
| 新增带宽/眼/帧 | 拷入 10 MB + 混合读写 20 MB + 拷回 10 MB ≈ 40 MB |
| 90 Hz × 2 眼 | **7.2 GB/s** |
| 新增绘制 | 1 次全屏 pass，2.56 Mpx |

RX 9070 XT 有数百 GB/s 带宽，无压力。

---

## 八、风险与注意事项

1. **`w` 在 `d=0` 必须严格为 0** —— `saturate(d/band)` 保证这点，不要加 epsilon。
2. **`bandPx` 大于 `min(w,h)/2` 时钳制** —— 防止带宽吃掉整个矩形。
3. **guides / depth 的拷贝路径不能套用** —— 现有 `u.twin->width == cut.width` 保护要保留，只作用于主目标。
4. **不能对 swapchain 开 SRGB RTV** —— 会双次 sRGB 编码，边缘出现色偏。必须用 `blend` 中转。
5. **`rec.list` 在 `bridge_finish` 里可以继续录命令** —— 现有代码已在录 `CopyTextureRegion` 和 `ResourceBarrier`，说明 `split::cut` 之后 list 仍可录制。

---

## 九、验证方法

### 编译后

```bash
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep -o 'dlssnr_[A-Za-z0-9_]*' | sort -u | wc -l
# 应为 29（不新增导出）

strings -a nvngx.dll_dlssnr.dll | grep -c "bandPx\|edge soften"
# 若加了诊断字符串，应 >= 1
```

### 运行后

用同一张静帧（或暂停画面），跨接缝取一条 200px 长的水平扫描线：

- **期望**：亮度从原始值单调、平滑地过渡到 DLSS 值，无跳变
- **判据**：扫描线一阶差分相邻像素变化 < 1 LSB
- **对比基线**：改动前该处是 4.5 LSB 的阶跃

---

## 十、参数汇总

| 参数 | 建议值 | 说明 |
|---|---|---|
| `bandPx` | **320** | 可运行时从 `nr_fovea.txt` 读取 |
| 边界处理 | `min(dx, dy)` 四边同时 | 四条边都是接缝 |
| 格式 | 全部 `B8G8R8A8_UNORM` | 不做色彩转换 |
| 混合空间 | 编码域 | 见第六节 |
| 抖动 | 可选 ±1 LSB | 只在能看到色带时加 |
| 显存 | 20.5 MB | 2 张 1600×1600 |

---

## 十一、与其他方案的关系

| 方案 | 关系 |
|---|---|
| 方案 B（菱形 + 两次旋转） | **可叠加**。菱形解决「边界方向扎眼」，本方案解决「阶跃色差」。叠加时 `bandPx` 按菱形的内切半径计算 |
| SpatialCompression（v7–v9） | **互斥**（本方案在 v4 基线上加，spatial 改动在另一分支） |
| 椭圆遮罩 | 本方案是它的简化版；椭圆只需把 `d` 换成椭圆隐函数值 |

---

*文档生成：2026-11-30*
