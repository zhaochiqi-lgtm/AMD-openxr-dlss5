# 无头显 OpenXR 测试环境（MockXR）

> 建立时间：2026-12-01
> 用途：没有头显时，让 OpenXR 程序（OFRX 层）能完整跑起来

---

## 一、为什么需要它

OFRX 是一个 **OpenXR 隐式 API 层**。它只有在下面这条链路存在时才会被加载：

```
游戏/程序 → OpenXR Loader → Runtime（运行时） → 层挂载 → 游戏的 xrEndFrame / xrReleaseSwapchainImage
```

没有头显时，Virtual Desktop 的 runtime 拒绝创建会话（`No usable OpenXR runtime/HMD`），
前面的链路断在第一步，层根本不会被调用，什么也测不了。

**MockXR 就是一个假的 OpenXR runtime**：它回答 OpenXR 需要的那几十个函数，
报告一个固定的双眼头显，提供 application 可以渲染进去的 swapchain。
**没有合成器、不显示画面、不需要头显**，但它让整条 OpenXR 调用链完整存在。

---

## 二、组成

| 文件 | 作用 |
|---|---|
| `F:\AI\001\openxr-dlss5\scratch\mockxr\mockxr.cpp` | 源码 |
| `F:\AI\001\openxr-dlss5\scratch\mockxr\mockxr.dll` | 编译产物（x64, MSVC） |
| `F:\AI\001\openxr-dlss5\scratch\mockxr\mockxr.json` | runtime 清单 |
| `F:\AI\001\openxr-dlss5\scratch\mockxr\mockxr.log` | 运行日志（每帧 xrEndFrame 记录） |
| `F:\AI\001\openxr-dlss5\scratch\mockxr\active_runtime_backup.json` | 原始 runtime 备份 |

### 参数

| 环境变量 | 默认 | 说明 |
|---|---|---|
| `MOCKXR_EYE_WIDTH` | 2700 | 每眼宽度 |
| `MOCKXR_EYE_HEIGHT` | 2720 | 每眼高度 |

---

## 三、怎么用

### 3.1 编译

```powershell
$vs = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools'
$vcvars = "$vs\VC\Auxiliary\Build\vcvars64.bat"
$inc = 'F:\AI\001\openxr-dlss5\deps\ofxr-v010\external\OpenXR-SDK\include'
$src = 'F:\AI\001\openxr-dlss5\scratch\mockxr\mockxr.cpp'
$out = 'F:\AI\001\openxr-dlss5\scratch\mockxr\mockxr.dll'
$cmd = "call `"$vcvars`" >nul 2>&1 && cl /nologo /EHsc /std:c++17 /O2 /utf-8 /I`"$inc`" `"$src`" /Fe:`"$out`" /link /DLL d3d11.lib dxgi.lib"
cmd /c $cmd
```

### 3.2 运行任何 OpenXR 程序

```powershell
# 关键：XR_RUNTIME_JSON 强制 loader 用 MockXR，不用系统默认的 Virtual Desktop
$env:XR_RUNTIME_JSON = 'F:\AI\001\openxr-dlss5\scratch\mockxr\mockxr.json'
& 'J:\ml-sharp_amd_portable3\python3\python.exe' `
    'J:\ml-sharp_amd_portable3\tools\openxr_b_player2.py' `
    --root 'J:\ml-sharp_amd_portable3\output\k8_b_stream' `
    --fps 20 --backend d3d11 --openxr-version 1.1
```

> ⚠️ `--backend d3d11` **必须**：MockXR 提供的是 D3D11 纹理，GL 后端会 `glBindTexture` 失败。
> ⚠️ `--openxr-version 1.1` **必须**：1.0 的 `api_version=(1<<48)` 是裸 int，pyopenxr 会崩。

### 3.3 验证层是否被加载

```powershell
# OFXR 层自己的探针日志
Get-Content 'C:\Users\35051\AppData\Local\OFXR Bridge\RuntimeLayer\v059\nr_probe.log' -Tail 20

# 期望看到
#   [probe] xrNegotiateLoaderApiLayerInterface called
#   [probe] release_swapchain_image entered
#   [eye] 0: rect 0,0 2282x2300 slice 0 | fov L=-0.9000 R=0.9000 U=0.9000 D=-0.9000
```

---

## 四、注册 OFXR 层（关键，且容易错）

层清单必须是这个格式（`disable_environment` 是**字符串**，不是对象）：

```json
{
    "file_format_version": "1.0.0",
    "api_layer": {
        "name": "XR_APILAYER_XRFrameBridge_diagnostic",
        "library_path": ".\\XR_APILAYER_XRFrameBridge_diagnostic.dll",
        "api_version": "1.0",
        "implementation_version": "1",
        "description": "OFXR Bridge diagnostic layer",
        "functions": {
            "xrNegotiateLoaderApiLayerInterface": "xrNegotiateLoaderApiLayerInterface"
        },
        "disable_environment": "DISABLE_XR_APILAYER_XRFRAMEBRIDGE_DIAGNOSTIC"
    }
}
```

保存到 `C:\Users\35051\AppData\Local\OFXR Bridge\RuntimeLayer\v059\XR_APILAYER_XRFrameBridge_diagnostic.json`，
然后注册：

```powershell
$regPath = 'HKCU:\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit'
New-Item -Path $regPath -Force | Out-Null
New-ItemProperty -Path $regPath `
  -Name 'C:\Users\35051\AppData\Local\OFXR Bridge\RuntimeLayer\v059\XR_APILAYER_XRFrameBridge_diagnostic.json' `
  -Value 0 -PropertyType DWord -Force
```

**踩过的坑**：
- `disable_environment` 写成对象 `{"KEY": "1"}` → loader 报 `missing "disable_environment"`
- `disable_environment` 放在 `api_layer` 外面 → 同样报错
- **正确：字符串，放在 `api_layer` 内部**

---

## 五、已修的上游 bug

跑通这条链路时修了 6 个 bug，都在第三方代码里，不在本项目：

### 5.1 pyopenxr（`python3\Lib\site-packages\xr\platform\windows.py`）

| # | Bug | 修法 |
|---|---|---|
| 1 | `GraphicsRequirementsD3D11KHR.__init__` 的 `adapter_luid: _LUID = 0` 默认值是 int | 改成 `_LUID()` |
| 2 | `_LUID` 字段名是 `low_part`/`high_part`，调用方要 `.low`/`.high` | 加 property 别名 |
| 3 | `GraphicsBindingD3D11KHR.device` 和 `SwapchainImageD3D11KHR.texture` 声明为 `POINTER(c_int)` | 改成 `c_void_p` |

备份：`windows.py.bak_ofxr`

### 5.2 播放器（`tools\_openxr_d3d11.py`）

| # | Bug | 修法 |
|---|---|---|
| 4 | `D3D11CreateDevice` 没声明 argtypes，`c_void_p` 被当成 int | 显式声明全部参数类型 |
| 5 | `_release()` 收到 `c_void_p` 时 `_raw_vtable` 报类型错 | 统一转 int |
| 6 | `GetDesc1` / `EnumAdapters1` 同上 | 统一 `ctypes.c_void_p()` 包装 |

### 5.3 播放器命令行（`tools\openxr_b_player2.py`）

| # | Bug | 修法 |
|---|---|---|
| 7 | `--openxr-version 1.0` 时传 `api_version=(1 << 48)`（裸 int） | 用 `--openxr-version 1.1` 绕过 |

---

## 六、当前状态

### ✅ 已验证可用

```
ApiLayerInterface::LoadApiLayers succeeded loading layer XR_APILAYER_XRFrameBridge_diagnostic
[probe] release_swapchain_image entered          ← 层在每帧被调用
[eye] 0: rect 0,0 2282x2300 slice 0 | fov L=-0.9000 R=0.9000 U=0.9000 D=-0.9000
```

层读到了眼睛矩形和 FOV，说明 **OpenXR → 层** 这一段完全通了。

### ❌ 还没通

`nr.log` 不存在 —— `EyeProcessor` 没有初始化。

原因：层只在 **帧生成交换链**（`create_d3d12_frame_generation_swapchains`）创建时才初始化 NR。
这个播放器用 D3D11 单交换链，不触发帧生成路径。

### 下一步选项

1. **让 MockXR 走 D3D12**：层需要 D3D12 队列才建 NR。
   但播放器是 D3D11，需要跨 API 互操作，代价大。
2. **给播放器加 D3D12 后端**：播放器没有这个后端。
3. **接受这一层验证**：MockXR 已证明「层能被加载、能收到帧」，
   剩下的 NR 初始化在真实游戏里已验证过（v4 可用）。

---

## 七、还原

```powershell
# 还原 OpenXR runtime
$b = Get-Content 'F:\AI\001\openxr-dlss5\scratch\mockxr\active_runtime_backup.json' | ConvertFrom-Json
Set-ItemProperty -Path 'HKCU:\SOFTWARE\Khronos\OpenXR\1' -Name 'ActiveRuntime' -Value $b.HKCU
# HKLM 需要管理员，原值见备份文件

# 移除层注册
Remove-Item 'HKCU:\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit' -Recurse
```

> ℹ️ 当前 OFXR 层注册和 ActiveRuntime 都已改。**测试完记得还原**，
> 否则 Virtual Desktop 头显会连不上。
