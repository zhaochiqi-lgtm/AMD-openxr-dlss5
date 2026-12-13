# dlssnr-amd.ini 精简说明

> 时间：2026-12-01
> 需求：简化 ini，删掉不需要的调试选项
> 结果：**36,784 B / 773 行 → 4,204 B / 96 行**（11.4%）

---

## 一、怎么做的

不是删原文件的行，而是**新建一份精简版**替换它，并把完整原版留在旁边：

```
dlssnr-amd.ini                              ← 精简版（游戏读这个）
dlssnr-amd.ini.full-backup-20261201-080525  ← 完整原版（36,784 B，随时可还原）
```

还原只需一条命令：

```powershell
$d = 'C:\Users\35051\AppData\Local\OFXR Bridge\RuntimeLayer\v059'
Copy-Item "$d\dlssnr-amd.ini.full-backup-20261201-080525" "$d\dlssnr-amd.ini" -Force
```

---

## 二、为什么可以删这么多

这个 ini 原本是 **ReShade 插件**的配置文件，有 13 个节、约 150 个 key。
但游戏是**通过 OpenXR 层**跑的，走的是 `dlssnr_call_evaluate_queue` 这条路径——
**网络的六个控制参数（Intensity / Style / LocalStructure / LocalTone / SkinStructure / AutoMask）
是层在 `nr_runtime.cpp` 里写死传进去的，根本不读 ini。**

所以 `[DlssNr]`、`[RenoDX]`、`[Preprocess]`、`[Inspect]`、`[HudFix]`、`[Layer1]`
这六个节在 OpenXR 路径上**一个 key 都不会被读取**。其中 `[Inspect]` 和 `[HudFix]` 就是纯调试用的。

---

## 三、精简版保留了什么（全部是 OpenXR 路径真正读的）

| 节 | 保留的 key | 读取位置 |
|---|---|---|
| `[Network]` | `Model` / `Hotkey` / `Sound` / `Residency` / `Motion Without Depth` / `Resize History` / `Style Grade` / `Style Grade Acceleration` / `OSD` / `Memory Guard` / `History Precision` | `NetworkSwitch::frame()`（`nr_pe_session.cpp:1322`）等 |
| `[CC_SILVER_AARDWOLD_OPTIMIZED]` | `Layers = 3` | 网络档次选择 |
| `[CC_SMALL_FP8_OPTIMIZED]` | `Layers = 0` | 同上 |
| `[GPU]` | `Architecture = auto` | `gpu_manual()`（`nr_pe_config.cpp:1845`） |
| `[Log]` | `Enabled = 1` / `ClearOnStart = 1` | `nr_pe_log.cpp` 启动时读一次 |
| `[NRControl]` | `Language` / `PassOptiScalerKey` | 菜单语言、按键穿透 |

所有值都与完整版**逐字一致**，见下面的验证。

---

## 四、验证

用程序按 `parse()` 与 `ini_network_key()` 的真实规则解析两个文件，逐 key 比对：

```
1. [Network] 11 个 key          全部 PASS（值完全一致）
2. 两个 Layers                  全部 PASS
3. [GPU] / [Log] 3 个 key       全部 PASS
4. [NRControl]                  全部 PASS
5. 六个不读的节                 全部不存在 PASS
6. 体积：full 36,784 B -> lite 4,204 B (11.4%)
```

另外模拟了**热键切换网络**的回写（`NetworkSwitch::write_key`）：
只替换 `[Network] Model` 那一行，其余 5 个节与注释完整保留，文件从 4,204 → 4,210 B。
这说明精简版不会被 DLL 的自动回写破坏。

三处部署的 MD5 全部为 `898630AF7C23C83EBE31A787676B5F0F`，无 BOM。

---

## 五、部署位置

| 位置 | ini | 完整备份 |
|---|---|---|
| `C:\Users\35051\AppData\Local\OFXR Bridge\RuntimeLayer\v059` | ✅ 4,204 B | ✅ |
| `C:\Users\35051\Desktop\EasyUEVR-3dofAvowed\ofxr1\ofxr` | ✅ 4,204 B | 原本没有 ini，本次新增 |
| `C:\Users\35051\Desktop\EasyUEVR-3dofAvowed\OFXR-v010-NR\ofxr` | ✅ 4,204 B | ✅ |

---

## 六、如果以后想改回「完整配置」

有两种情况：

1. **只是想临时换个网络 / 关掉日志** —— 直接改精简版里的 `[Network] Model` 或 `[Log] Enabled`，
   不用还原完整版。
2. **想用 ReShade 路线的功能**（RenoDX / Preprocess / Inspect / HudFix / Layer1）——
   把 `.full-backup-*` 改名回 `dlssnr-amd.ini` 即可。

> ⚠️ 注意：精简版里**没有** `[DlssNr]` 的 `Intensity` / `Style` 这类 key，因为 OpenXR 路径不读它们。
> 想调整这些，要改的是**层**（`deps\ofxr-v010\src\nr\nr_runtime.hpp` 的 `Settings` 默认值），
> 不是 ini。改完需要重新编译层。

---

*文档生成：2026-12-01*
