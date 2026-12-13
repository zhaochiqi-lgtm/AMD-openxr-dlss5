# 任务：羽化修复（第六次构建）

## 一句话

上一次的羽化**从未生效**：`Session::set_feather_mask()` 全项目没有调用点，`feather_side`
永远是 0，运行时没分配遮罩，`record_all` 也永远收不到 mask。

这次改成**从 mask 纹理自身推导尺寸**，不依赖任何外部 setter。

---

## 先回你两条反馈

**1. `ID3D12CommandQueue` 前向声明——我的问题，已修。**

我确认过：`nr_dlssnr_model.hpp` 只有

```cpp
struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;
```

本次新增的 `ID3D12CommandQueue*` 参数需要第四行。**包里已经补上了**（在 `ID3D12GraphicsCommandList`
之前）。以后每次打包前我都会 grep 一遍所有新引入的 D3D 接口类型。

**2. `PipelineInfoMain` 的 ImGui 适配——这个我修不了。**

它在 `nr_pe_menu_vk.inl` 用的 ImGui API 上，是**工具链里 ImGui 版本**与源码写法的差异，
不在我改的文件里。包里的 `nr_pe_menu_vk.inl` 是上游原样，你那边继续按你的适配补，
或者把补丁内容贴给我、我固化进包模板。

---

## 你会收到

`dlssnr-src-feather2.zip`（5.3 MB）。

**已含全部补丁：ACO + queue evaluate + subrect + 羽化 + 本次的 feather_side 自动推导。**

---

## 第 1 步：环境 / 第 2 步：解压

```bash
mkdir -p ~/ofxr-feather2 && cd ~/ofxr-feather2
unzip -q /path/to/dlssnr-src-feather2.zip
ls          # windows/ toolchain/
```

---

## 第 3 步：源码已预打补丁，**不要改任何代码**

本次相对上一次的改动**只有一处**（`nr_pe_session.cpp`，`run_d3d12_queue` 开头）：

```cpp
    if (!s.ensure_d3d12_device(f.device)) return false;
    // The feather mask, when the caller brought one: its side IS the mask size, so nothing has to
    // be configured separately - a frame without a mask keeps the hard edge, and the first frame
    // that has one sets the size the runtime is built with.
    if (f.mask != nullptr && s.feather_side == 0) {
        const D3D12_RESOURCE_DESC mask_desc = f.mask->GetDesc();
        if (mask_desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
            mask_desc.Format == DXGI_FORMAT_R32G32B32A32_FLOAT && mask_desc.Width == mask_desc.Height) {
            s.feather_side = static_cast<uint32_t>(mask_desc.Width);
            log("[nr] feather mask %ux%u", s.feather_side, s.feather_side);
        }
    }
```

**为什么这样就能生效**：`ensure_runtime`（会读 `control_mask_config()`）在 `run_after` 里面，
而这段在它之前跑。第一帧带 mask 时尺寸就定下来，运行时按它分配 `mask_image`。

---

## 第 4 步：依赖（同前）

```bash
cd ~/ofxr-feather2
mkdir -p artifacts/ref/DLSS5-Feeder/external
git clone --depth 1 https://github.com/TsudaKageyu/minhook.git artifacts/ref/DLSS5-Feeder/external/minhook
git clone --depth 1 https://github.com/ocornut/imgui.git toolchain/imgui-nr
```

继续复用你那份修补过的 `build_optiscaler_nr.sh`，以及 `nr_pe_menu_vk.inl` 的 ImGui 适配。

---

## 第 5 步：构建

```bash
cd ~/ofxr-feather2
chmod +x windows/build/build_optiscaler_nr.sh
bash windows/build/build_optiscaler_nr.sh artifacts/windows/optiscaler 2>&1 | tee build.log
```

---

## 第 6 步：验证

```bash
cd ~/ofxr-feather2/artifacts/windows/optiscaler

# 1) 导出（29 个）
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep -o 'dlssnr_[A-Za-z0-9_]*' | sort -u | wc -l

# 2) 本次改动的字符串必须存在
strings -a nvngx.dll_dlssnr.dll | grep -c "feather mask %ux%u"

# 3) 大小与校验
ls -l nvngx.dll_dlssnr.dll
md5sum nvngx.dll_dlssnr.dll
```

第 2 条能搜到 `feather mask %ux%u` 就说明新代码进了二进制。

### 交付

```bash
cp nvngx.dll_dlssnr.dll /mnt/z/AI/002/ofxr/out/
```

**请把 1、2、3 的输出贴回来。**

---

## 补充说明

**这次的羽化曲线也换了**，但那是宿主侧（我这边的 `create_feather_mask`），不在这个包里。
曲线按 VaM 的 `dx11compositor.cpp ps_fs` 实现：

```hlsl
float2 q = abs(u) * 2.0 / max(fovRect.zw, 1e-4);
float d = max(q.x, q.y);                          // 1.0 正好在裁剪边界
float w = 1.0 - smoothstep(1.0 - 2.0 * feather, 1.0, d);
textureColor = lerp(textureColor, answer, w);
```

关键：渐变带**完全在方形内部**、宽度是 `2 × feather`，**边界处 w = 0.5**
（原图和 NR 各半）—— 这就是"向内重叠 + 双向渐变"。
