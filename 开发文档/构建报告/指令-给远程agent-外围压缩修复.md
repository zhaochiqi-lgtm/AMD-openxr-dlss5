# 任务：修复外围压缩不生效（第八次构建）

## 一句话

上一次的 `SpatialCompression` 补丁有**两个 bug**，所以 `spatial` 一次都没生效：

1. **悬空指针**：`spatial_settings` / `spatial_frame` 是 `else if` 块内的局部变量，
   离开块就销毁，而 `run_after` 用的是指向它们的 `r.wilsjo2`。
2. **进不去的分支**：条件是 `s.spatial_on && f.motion != nullptr`，而宿主从来不传 motion，
   所以整个 wilsjo2 分支从来没有执行过。

**两个都修了，源码已打好补丁。**

---

## 上次的日志证据

```
[nr] peripheral compression on: centre 50.0,50.0 work 60.0,60.0    ← 设置到了
images in 2700x2720, out 2700x2720 (x2)                            ← 但网络还是全尺寸
```

设置到了，但 `spatial_layout` 从没被调用过 —— 因为 wilsjo2 分支根本没进。

---

## 本次改动（`nr_pe_session.cpp`，`run_d3d12_queue`）

**改前**：

```cpp
EngineResources r{};
...
if (f.wilsjo2 != nullptr) {
    r.wilsjo2 = f.wilsjo2;
} else if (s.spatial_on && f.motion != nullptr) {   // ← motion 永远为空，进不去
    nr::wilsjo2::Settings spatial_settings{};       // ← 块内局部
    Session::Wilsjo2Frame spatial_frame{};          // ← 块内局部
    spatial_frame.settings = &spatial_settings;
    r.wilsjo2 = &spatial_frame;                     // ← 指向即将销毁的栈
}
...
run_after(..., r, ...);                             // ← 野指针
```

**改后**：

```cpp
EngineResources r{};
// These outlive the branch below: run_after reads them through r.wilsjo2, and a pointer to
// a block-scoped temporary is a dangling pointer.
nr::wilsjo2::Settings spatial_settings{};
Session::Wilsjo2Frame spatial_frame{};
...
} else if (s.spatial_on) {                          // ← 去掉 motion 条件
    spatial_settings.spatial = true;
    ... (centre/work/offset/shift/controls)
    spatial_frame.settings = &spatial_settings;
    spatial_frame.hdr = f.linear_hdr;
    r.wilsjo2 = &spatial_frame;
}
```

---

## 你会收到

`dlssnr-src-spatial2.zip`（5.3 MB）。

**已含全部补丁：ACO + queue evaluate + subrect + feather + spatial + 本次修复。**

---

## 第 1 步：环境 / 第 2 步：解压

```bash
mkdir -p ~/ofxr-spatial2 && cd ~/ofxr-spatial2
unzip -q /path/to/dlssnr-src-spatial2.zip
ls          # windows/ toolchain/
```

---

## 第 3 步：源码已预打补丁，**不要改任何代码**

相对上一版的改动只有两处，都在 `nr_pe_session.cpp` 的 `run_d3d12_queue` 里：

1. `nr::wilsjo2::Settings spatial_settings{}` 和 `Session::Wilsjo2Frame spatial_frame{}`
   从 `else if` 块内**移到 `EngineResources r{}` 之后**（函数作用域）
2. `else if (s.spatial_on && f.motion != nullptr)` → `else if (s.spatial_on)`

**不要把它们改回块内** —— 那样指针又会悬空。

---

## 第 4 步：依赖（同前）

```bash
cd ~/ofxr-spatial2
mkdir -p artifacts/ref/DLSS5-Feeder/external
git clone --depth 1 https://github.com/TsudaKageyu/minhook.git artifacts/ref/DLSS5-Feeder/external/minhook
git clone --depth 1 https://github.com/ocornut/imgui.git toolchain/imgui-nr
```

继续复用你那份修补过的 `build_optiscaler_nr.sh`，以及 `nr_pe_menu_vk.inl` 的 ImGui 适配。

---

## 第 5 步：构建

```bash
cd ~/ofxr-spatial2
chmod +x windows/build/build_optiscaler_nr.sh
bash windows/build/build_optiscaler_nr.sh artifacts/windows/optiscaler 2>&1 | tee build.log
```

---

## 第 6 步：验证

```bash
cd ~/ofxr-spatial2/artifacts/windows/optiscaler

# 1) 导出数量（应为 30）
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep -o 'dlssnr_[A-Za-z0-9_]*' | sort -u | wc -l

# 2) 新导出存在
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep dlssnr_call_set_spatial

# 3) 关键字符串
strings -a nvngx.dll_dlssnr.dll | grep -c "peripheral compression"
strings -a nvngx.dll_dlssnr.dll | grep -c "spatial_layout"

# 4) 大小与校验
ls -l nvngx.dll_dlssnr.dll
md5sum nvngx.dll_dlssnr.dll
```

**第 3 条的 `spatial_layout` 必须 ≥ 1** —— 本次包在 `nr_wilsjo2.hpp` 的 `done()`
里加了诊断日志（`spatial_layout: ACTIVE/off`），下一轮就能直接看到它为什么失效。

### 交付

```bash
cp nvngx.dll_dlssnr.dll /mnt/z/AI/002/ofxr/out/
```

**请把 1、2、3、4 的输出贴回来。**

---

## 上一轮为什么失败（供你理解，不用改）

`spatial_layout()` 有 7 步校验，任何一步 false 都会让它返回 off：

```cpp
// nr_wilsjo2.hpp
if (!s.spatial || W < 2 || H < 2 || !finite(g) || g < 0.25f || g > 2.0f) return done(false);
if (!axis_valid(centre, work, offset, shift)) return done(false);   // centre < work!
if (work[0] == 100 && work[1] == 100) return done(false);
...
```

**`centre` 必须严格小于 `work`**：`centre=90, work=60` 是非法组合
（中心带比压缩后的总宽还大）。现在宿主配的是 `centre=50, work=60`。

但即使参数合法，上面那两个 bug 也让代码根本走不到 `spatial_layout`。
