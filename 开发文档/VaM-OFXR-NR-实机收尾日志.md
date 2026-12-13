# VaM 走 OFXR 层 DLSSNR — 实机收尾日志

> 日期：2026-12-01 21:07–21:12 (Asia/Hong_Kong)
> GPU：AMD Radeon RX 9070 XT（RDNA4 / gfx1201）
> 头显运行时：Virtual Desktop VDXR（`virtualdesktop-openxr.json`）
> 层：`XR_APILAYER_XRFrameBridge_diagnostic.dll` @ v059
> 目标：让 VaM 的 D3D11 OpenXR 会话吃到 **OFXR 层端**的 DLSSNR（不碰 VaM 自带的 `openvr_api.dll` 路线）

---

## 一、结论

**生效。** `asked 17672 / ran 17495 = 99.0%`，建网完成后零丢帧；`PageUp` 开关画面可辨。

```
[nr] NR run statistics, the last 300 s:
[nr]   NR (no chain): asked 17672, ran 17495 (99.0 %), passed through 177
[nr]     longest stretch without NR: 1.7 s, ended 298 s ago, began with:
[nr]           building the network in the background; frames pass through until it is ready
[nr]          177 x  [expected] first 0 s, last 299 s ago: building the network in the background...
```

177 帧的「未跑」全部落在启动建网那 1.7 秒里，属于设计内行为（网络还没建好时帧直通）。
建网完成后 18 600+ 行日志里再无一例 `declined`。

---

## 二、链路

```
VaM.exe (-vrmode OpenVR)
   │
   ├─ VaM_Data\Plugins\openvr_api.dll   ← 纯 OpenComposite（7B600FA4），不含内置 DLSSNR
   │     └─ 把 VaM 的 D3D11 纹理提交成 OpenXR 会话（XR_KHR_D3D11_enable）
   │
   └─ OFXR 层（隐式 API layer，HKCU Implicit 注册）
         ├─ xrReleaseSwapchainImage：拿应用刚释放的纹理
         ├─ D3D11 → 共享 D3D12 纹理（D3D11D3D12SwapchainInterop）
         ├─ EyeProcessor::process() → nvngx.dll_dlssnr.dll（25D347B4）
         │     └─ 网络跑在层自己开的 Vulkan 设备上（ACO machine code）
         └─ 结果拷回应用纹理（publish_source）
```

关键点：**NR 全部由 OFXR 层提供**，VaM 侧 `openvr_api.dll` 保持纯 OpenComposite 不动。

---

## 三、这次修掉的问题

> 先说清楚因果关系：**19:41 那次 VaM 失败的唯一原因是 3.2（跨会话队列）**。
> 3.1 是排查过程中额外发现的部署坑——它没有造成那次失败，但让诊断走了一段弯路，
> 而且不修的话下一次托盘重启就会把新版打回旧版。

### 3.1 部署坑：tray 会把 v059 打回旧版

时间线：

```
18:38:46  备份旧 DLL → 914B9D96，部署新构建 D1B4F8F8
19:41:09  启动 VaM（dlssnr-run.txt）              ← 此时 v059 里是 D1B4F8F8
19:48:10  VaM 退出（ReShade.log）
19:49:23  OFXRBridgeTray 启动                     ← 把 v059 换回它自己 ofxr\ 目录里的 914B9D96
19:56     我去查 v059，看到 914B9D96 —— 于是误判成「新层没部署」
```

`OFXRBridgeTray.exe` 启动时会把 `...\OFXR-v010-NR\ofxr\` 里的 DLL 复制到
`%LOCALAPPDATA%\OFXR Bridge\RuntimeLayer\v059\`。只改 v059 不改 tray 自带副本，下次托盘
一起来就被打回旧版。`914B9D96`（11-30 构建）不含任何 D3D11 NR 代码：

| 字符串 | `914B9D96`（被打回的版本） | `D1B4F8F8`（12-01 构建） |
|---|:--:|:--:|
| `[probe] d3d11 swapchain` | ✗ | ✓ |
| `d3d11 carrier not started` | ✗ | ✓ |
| `[probe] nr skip` | ✗ | ✓ |
| `first frame the network answered` | ✗ | ✓ |

用旧 DLL 单独跑 `xr_d3d11_test.exe` 可以确认：**`nr.log` 根本不生成**，没有任何 D3D11 NR 入口。

> 注：19:47 那次 VaM 的 `nr.log` 里确实出现了 `first frame the network answered` —— 但这个字符串
> 只在 `D1B4F8F8` 里有（`5fce6e1` 才加的），`914B9D96` 里没有。说明 **19:41 那次 VaM 实际加载的
> 是 D1B4F8F8**，是 19:49 tray 启动之后才被打回 `914B9D96` 的。所以 19:47 的第一会话 `ran=1` 是真的，
> 那次失败纯粹是 3.2 的跨会话问题。

**修法**：部署必须同时覆盖两个位置（见第五节）。

### 3.2 跨会话 D3D12 队列不匹配（VaM 实机才暴露）

OpenComposite 会先建一个探测用会话，拿到游戏真实纹理后再 `ShutdownSession()` 重建
（`XrBackend::CheckOrInitCompositors` → "Recreating OpenXR session for application graphics API"）。
转发器的 `Session::Impl::own_queue` 绑定它见的第一个队列，而它的命令列表和完成 fence 都跟着
这一个队列走。第二个会话换了队列，于是每一帧：

```
if (f.queue != s.own_queue) { s.status = "the frame is on another D3D12 queue than the network's"; return false; }
```

对外只显示 `model evaluate queue (D3D12): the queue-level hand-over declined`（1226 条）。

**识别特征**：第二会话 `nr.log` 全是 `ran=0`，且 `dll_calls` 冻在某个值不再增长——
说明转发器根本没被调用（不是网络跑了但拒绝）。

**修法**：新增 `acquire_shared_d3d12_device_for_d3d11()`，按适配器 LUID 在进程内复用同一对
D3D12 device/queue；会话销毁只 Release 引用，不真正销毁。提交 `f4fa537`。

---

## 四、验证

### 4.1 复现用的测试台

`scratch/mockxr/xr_d3d11_two_sessions.cpp` — 一个进程里开两个 D3D11 OpenXR 会话，
各自独立 D3D11 device，模拟 OpenComposite 的「探测会话 + 真实会话」。

> 附带修了 MockXR 的一个测试盲区：`xrPollEvent` 用静态标志只给第一个会话发 `READY`，
> 第二会话永远 begin 不了。测试改为直接 `xrBeginSession`。

### 4.2 结果

| 测试 | 修复前 | 修复后 |
|---|---|---|
| D3D11 双会话（300 帧×2） | 第二会话 `ran=0`，`dll_calls` 冻结在 1046 | 第二会话 `ran=1`，`dll_calls=402` 且持续增长 |
| D3D11 单会话（300 帧） | — | `564 evaluations ran the network, 33 passed through` |
| D3D12 回归（300 帧） | — | `564 evaluations ran the network`，无退化 |
| **VaM 实机** | 第二会话全 `declined` | `asked 17672 / ran 17495 (99.0%)` |

VaM 层侧 `nr.log`（两个会话共用同一队列，这就是修复生效的直接证据）：

```
[nr] ensure: device=000001552AE575A0 queue=000001552B0D3AF0 count=1 extent=2700x2720
[nr] ensure: device=000001552AE575A0 queue=000001552B0D3AF0 count=1 extent=2700x2720
...
[nr] process #1000:  ran=1 1600x1600 at 222,622 (0.21 ms) dll_calls=500  last_dll=1
[nr] process #2000:  ran=1 1600x1600 at 222,622 (0.27 ms) dll_calls=30   last_dll=1
[nr] process #3000:  ran=1 1600x1600 at 222,622 (0.39 ms) dll_calls=530  last_dll=1
[nr] process #10000: ran=1 1600x1600 at 222,622 (0.28 ms) dll_calls=4030 last_dll=1
[nr] process #18000: ran=1 1600x1600 at 222,622 (0.24 ms) dll_calls=8030 last_dll=1
```

对比修复前（同一台机器、同一个 VaM，DLL 是 `D1B4F8F8`，还没有跨会话修复。
这段摘自在 21:07 那次运行**覆盖之前**读到的 19:47 版 `nr.log`，原文件已被覆盖）：

```
[nr] ensure: device=000001CE1C070B80 queue=000001CE1C70B160 ...   ← 第一会话
[nr] process #151: first frame the network answered: ran=1 1600x1600 at 877,622 (2.12 ms)
...
[nr] ensure: device=000001CE5BF8DCB0 queue=000001CE1BD8C750 ...   ← 第二会话换了 queue
[nr] process #2000: ran=0 1600x1600 at 222,622 (0.01 ms) dll_calls=46   last_dll=0
[nr] process #3000: ran=0 1600x1600 at 222,622 (0.01 ms) dll_calls=546  last_dll=0
[nr] process #4000: ran=0 1600x1600 at 222,622 (0.01 ms) dll_calls=1046 last_dll=0
```

---

## 五、当前部署

**两个位置必须同时更新**，否则 tray 启动时会把 v059 打回它自带副本的旧版（见 3.1）：

| 文件 | MD5 | 位置 |
|---|---|---|
| `XR_APILAYER_XRFrameBridge_diagnostic.dll` | `6BED16E65F2DA7CE940E64C00559E035` | `%LOCALAPPDATA%\OFXR Bridge\RuntimeLayer\v059\` |
| 同上（tray 自带的安装源） | `6BED16E65F2DA7CE940E64C00559E035` | `...\Desktop\EasyUEVR-3dofAvowed\OFXR-v010-NR\ofxr\` |
| `nvngx.dll_dlssnr.dll` | `25D347B46AE532D546826E83EF82C050` | 同 v059，**本次没动** |
| VaM `openvr_api.dll` | `7B600FA47323E89556F7D9901D148DC7` | `K:\VRGAME\vamclean\VaM_Data\Plugins\`，**纯 OpenComposite，未改动** |

回滚：`v059\XR_APILAYER_XRFrameBridge_diagnostic.dll.bak_pre_d3d11`（`914B9D96`）。

### 配置

- 启动：`VaM-OpenVR-DLSSNR.bat`（`OCU_DLSSNR=1`、`NR_D11_VK_KEYED_MUTEX=0`、`OCU_DLSSNR_FOVEA=1600`）
- 层端 NR 开关：`PageUp`（实测有效）
- 方框与软边：`v059\nr_fovea.txt`（当前 `1600 / 0 / 200 / 0 / 0 / 90 / 0 / 320`）
- `opencomposite.ini` 的 `useXeSS=true` 保持原样；DLSSNR 就绪时它不接管 eye 输出

### 现场日志归档

`build\logs-20261201-vam\`：

| 文件 | 字节 | 内容 |
|---|---:|---|
| `nr.log` | 5,001 | 层端 EyeProcessor：两个会话的 ensure / process / dll_calls |
| `dlssnr-amd.log` | 1,233,017 | forwarder：建网、evaluate、run statistics |
| `nr_probe.log` | 14,321 | 层探针：swapchain、release、eye rect |
| `nr_fovea.txt` / `ofxr_bridge.ini` / `opencomposite.ini` / `VaM-OpenVR-DLSSNR.bat` | — | 当次运行的配置快照 |

---

## 六、遗留 / 边界

- **性能未做 A/B。** `publish_source` 每帧两次全分辨率 `CopySubresourceRegion`（2700×2720），
  从 `nr.log` 的单帧耗时看（0.2–0.4 ms）应可忽略，但没有对照帧时间。
- **只在此一张卡上验证。** RX 9070 XT / gfx1201；共享纹理格式表覆盖常见 8/10/16-bit 颜色格式，
  其他卡的格式覆盖未实测。
- **VDXR 之外的运行时未测。** SteamVR / Quest Link 下的层加载顺序需要另行确认。
- **`nr_probe.log` 会被下一次运行覆盖**，长期对比要看 `nr.log` 与 `dlssnr-amd.log`。
