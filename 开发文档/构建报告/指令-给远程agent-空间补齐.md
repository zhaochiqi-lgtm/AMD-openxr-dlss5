# 任务：外围压缩补最后一处（第九次构建）

## 一句话

`spatial_layout: ACTIVE` 已经出现，`images in 1620x1632` 也对了 —— 压缩布局算出来了，
但网络仍然报 `invalid NR colour frame`，因为**packed 的运动矢量没有传给网络**。

**源码已打好补丁。**

---

## 上一轮的日志证据

```
[nr] spatial_layout: ACTIVE (W=2700 H=2720 g=1.000 centre=50.0,50.0 work=60.0,60.0)
[nr] images in 1620x1632, out 1620x1632 (x2)          ← 工作尺寸对了
[nr] wilsjo2 (ReShade route): the network: invalid NR colour frame   ← 但网络拒绝
```

---

## 本次改动（`nr_pe_session.cpp`，`SessionW2Io::network`）

**问题**：`e.motion` 只在有 depth 的分支里被设置。

```cpp
// 改前
if (c.depth.h && c.depth.h != &engine_.depth) {   // peripheral compression: the packed guides
    e.depth = frame_of(c.depth);
    e.motion = frame_of(c.motion);                // ← 只有这里有
    ...
} else if (asi_) { ... }
```

OpenXR 宿主没有 depth，所以 `c.depth.h` 为空，整个分支跳过 ——
**`e.motion` 留在 `engine_.motion`（neutral 场：R16G16、2700×2720），
而 flow 需要的是 `sp_motion`（RG32F、1620×1632）**。
尺寸和格式都对不上 → `invalid NR colour frame`。

**改后**：加一个 else if，depth 缺席时也把 packed motion 传进去。

```cpp
} else if (c.motion.h && c.motion.h != &engine_.motion) {
    // Peripheral compression without depth: the packed motion still has to reach the network.
    // Its rect and scale come from the packed layout, exactly as the depth branch sets them.
    e.motion = frame_of(c.motion);
    e.motion_x = e.motion_y = 0;
    e.motion_texture_width = e.motion.width; e.motion_texture_height = e.motion.height;
    e.motion_scale_x = c.motion_rect.width ? c.mv_x / float(c.motion_rect.width) : c.mv_x;
    e.motion_scale_y = c.motion_rect.height ? c.mv_y / float(c.motion_rect.height) : c.mv_y;
}
```

**注意**：`e.depth` 保持为空 —— flow 的 packing 段已经处理了这种情况：

```cpp
// nr_wilsjo2_flow.hpp L836
// Keep a valid sampled descriptor. SpatialGuides skips the depth fetch for an empty depth rectangle.
g.t1 = f.depth ? image_of(f.depth) : g.t2;
```

**不要为了"补齐"去伪造 depth 纹理** —— flow 明确支持空 depth rect，加了反而会改变 shader 的行为。

---

## 你会收到

`dlssnr-src-spatial3.zip`（5.3 MB）。

**已含全部补丁：ACO + queue evaluate + subrect + feather + spatial + 两处修复 + 本次。**

---

## 第 1 步：环境 / 第 2 步：解压

```bash
mkdir -p ~/ofxr-spatial3 && cd ~/ofxr-spatial3
unzip -q /path/to/dlssnr-src-spatial3.zip
ls          # windows/ toolchain/
```

---

## 第 3 步：源码已预打补丁，**不要改任何代码**

本次只改 `nr_pe_session.cpp` 的 `SessionW2Io::network` 一处（加一个 `else if`）。

---

## 第 4 步：依赖（同前）

```bash
cd ~/ofxr-spatial3
mkdir -p artifacts/ref/DLSS5-Feeder/external
git clone --depth 1 https://github.com/TsudaKageyu/minhook.git artifacts/ref/DLSS5-Feeder/external/minhook
git clone --depth 1 https://github.com/ocornut/imgui.git toolchain/imgui-nr
```

继续复用你那份修补过的 `build_optiscaler_nr.sh`，以及 `nr_pe_menu_vk.inl` 的 ImGui 适配。

---

## 第 5 步：构建

```bash
cd ~/ofxr-spatial3
chmod +x windows/build/build_optiscaler_nr.sh
bash windows/build/build_optiscaler_nr.sh artifacts/windows/optiscaler 2>&1 | tee build.log
```

---

## 第 6 步：验证

```bash
cd ~/ofxr-spatial3/artifacts/windows/optiscaler

# 1) 导出数量（应为 30）
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep -o 'dlssnr_[A-Za-z0-9_]*' | sort -u | wc -l

# 2) 新导出
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep dlssnr_call_set_spatial

# 3) 关键字符串
strings -a nvngx.dll_dlssnr.dll | grep -c "spatial_layout"
strings -a nvngx.dll_dlssnr.dll | grep -c "Peripheral compression without depth"

# 4) 大小与校验
ls -l nvngx.dll_dlssnr.dll
md5sum nvngx.dll_dlssnr.dll
```

**第 3 条第二个 grep 必须 ≥ 1** —— 它是本次补丁的新注释，能证明代码进了二进制。

### 交付

```bash
cp nvngx.dll_dlssnr.dll /mnt/z/AI/002/ofxr/out/
```

**请把 1、2、3、4 的输出贴回来。**

---

## 如果这次还是 `invalid NR colour frame`

请把 `dlssnr-amd.log` 里这几行贴回来：

```bash
grep -E "spatial_layout|images in|invalid NR colour|peripheral" dlssnr-amd.log | tail -30
```

那说明问题在 `wilsjo2_prepare` 建立的网络格式（`vf`）与 flow 实际喂给它的
`sp_colour` 格式之间，还有一处不一致 —— 我会从 `flow_network_format` 往上追。
