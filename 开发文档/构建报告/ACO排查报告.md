# ACO Mode 排查报告

> 时间：2026-12-01
> 现象：`ACO Mode: the ACO network did not build (capture pipeline: -3)`
> 结果：**已修复，`CC_SMALL_FP8_OPTIMIZED` 优化网络正常运行**

---

## 一、结论（两个独立问题，都已解决）

| # | 问题 | 根因 | 修复 |
|---|---|---|---|
| 1 | ACO 捕获失败 `capture pipeline: -3` | 用户环境变量 `NR_ACO_SHELL_DIR` 指向 **RDNA3** 的 shell 目录 | 删除该环境变量 |
| 2 | ACO 部分成功后**驱动崩溃** | 上游 0.1.0 打包遗漏 `*_grade_accel.spv` 的 ACO 模板 | 停用全部 14 个 `*_grade_accel.spv` |

两个问题叠加，第一个掩盖了第二个：先修好第一个，ACO 才能推进到第二个。

---

## 二、问题 1：`NR_ACO_SHELL_DIR` 指向 RDNA3

### 现象

```
[nr] ACO Mode: the ACO network did not build (capture pipeline: -3); building with the driver's compiler
[nr] CC_SMALL_FP8_OPTIMIZED (caller) but it needs ACO Mode (a driver with pipeline binaries): CC_SMALL_FP8
[nr] running CC_SMALL_FP8 instead
```

`-3` = `VK_ERROR_INITIALIZATION_FAILED`，出自 `nr_pipeline_binary.hpp:266`：

```cpp
check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &capture_ci, nullptr, &captured.pipeline),
      "capture pipeline");
```

### 根因

用户环境变量里残留了三个（以前做 RDNA3 测试时设的）：

```
NR_ACO_DIR       = C:\...\dlssnr-amd\aco              ← 与默认值相同，无害
NR_ACO_CACHE     = C:\...\dlssnr-amd\aco-cache        ← 与默认值相同，无害
NR_ACO_SHELL_DIR = C:\...\dlssnr-amd\aco\rdna3\shells ← ★ 有害
```

而 `nr_pipeline_binary.hpp` 的 `shell_dirs()` **无条件覆盖**正常搜索路径：

```cpp
inline std::vector<std::string> shell_dirs() {
    if(const char* p=std::getenv("NR_ACO_SHELL_DIR")) if(*p) return {p};   // ← 直接返回
    auto& s=mode();std::lock_guard<std::mutex> l(s.m);return s.shells;      // 正常：aco\shell → shaders → shaders\temporal
}
```

正常路径（`nr_pe_config.cpp:1946` 的 `binary::configure`）应该是：

```cpp
nr::binary::configure(bundle, {bundle + "\\shell", data + "\\shaders", data + "\\shaders\\temporal"}, ...);
```

### 为什么致命

RDNA4 网络的接口模板被换成了 RDNA3 的 shell，两者接口完全不同：

| shader | RDNA4 真实模板 | 被强制的 RDNA3 shell |
|---|---:|---:|
| `g_attn` | 1,384,972 B | 2,348 B |
| `g_fswin32` | 2,818,476 B | 2,348 B |
| `g_decups` | 10,772 B | 1,484 B |

RDNA3 的 shell 只有接口声明（2 KB 左右），RDNA4 的是完整网络内核（MB 级）。拿它当模板，驱动编译出的容器与 ACO 记录对不上，`vkCreateComputePipelines` 返回 `-3`。

### 修复

```powershell
[System.Environment]::SetEnvironmentVariable('NR_ACO_SHELL_DIR', $null, 'User')
```

原值已备份：`scratch\aco_test\env_backup.json`。**必须重启游戏**（环境变量在进程启动时读取）。

---

## 三、问题 2：`*_grade_accel.spv` 缺 ACO 模板导致驱动崩溃

### 现象

修好问题 1 后，ACO 能捕获绝大部分内核，但日志停在这一行后**游戏崩溃**：

```
[nr] ACO network: no template for temporal_post_fp32h16_grade_accel.spv;
     the driver compiles its own SPIR-V for the container
```

崩溃点是 `amdvlk64.dll + 0x21DA343`（栈 10 层全在 amdvlk64.dll），Windows 事件日志无 WER 记录。

### 根因

上游 0.1.0 **打包遗漏**：`aco/records/` 里没有 `*_grade_accel` 这几个 shader 的预编译模板。
于是 `nr_pipeline_binary.hpp` 走「无模板」分支，让 **AMD 驱动（LLPC 26.11.2）现场编译**这个 SPIR-V——驱动在这个 shader 上崩溃。

这是**上游的 bug**，与显示分辨率、游戏、本机配置无关。

### 修复

停用所有 `*_grade_accel.spv`（**必须递归整棵树**，每个网络目录各有一份）：

```powershell
$d = 'C:\Users\35051\AppData\Local\OFXR Bridge\RuntimeLayer\v059\dlssnr-amd'
Get-ChildItem $d -Recurse -Filter '*_grade_accel.spv' | ForEach-Object {
    Rename-Item $_.FullName ($_.FullName + '.disabled')
}
```

当前共 14 个（`aco\shaders` 4 + `aco\int4\shaders` 4 + `CC_SMALL_FP8_OPTIMIZED\shaders` 4 + `shaders` 2）。

**代价**：只损失 Natural / Cinematic 风格的「加速版」grade，两者改为逐步计算。
**不影响** Standard 风格（`Style=0`，当前用的就是它）。

### 验证

停用后日志：

```
[nr] Style grade acceleration: the shader folder has no *_grade_accel pipelines;
     Natural and Cinematic are graded step by step
[nr] network built at 1600x1600 on queue family 0 in 1.6 s
[nr] CC_SMALL_FP8_OPTIMIZED (layers: quality) serving
```

游戏正常运行，1466 次网络评估零错误。

> ⚠️ **重装/升级 DLSSNR-AMD 后必须重新执行这一步**，否则会再次崩溃。
> 作者包自带的 `fix-grade-accel.cmd` 就是做这件事的，可以直接用。

---

## 四、排查中排除的假设（避免重复劳动）

| 假设 | 如何排除 |
|---|---|
| 驱动不支持 pipeline binary | `vulkaninfo`：`VK_KHR_pipeline_binary` + `pipelineBinaries=true` 都在 |
| `CAPTURE_DATA` 标志本身有 bug | 写探针程序实测：多个 shader 带 `VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR` 全部 `VK_SUCCESS` |
| ACO 记录损坏 | 写程序解析 120 个 `.nrp`：全部合法，文件名与内嵌 `spv_hash` 一一对应 |
| 部署缺文件 | 与作者包 `dlssnr-amd` 逐文件比对：`CC_SMALL_FP8_OPTIMIZED` 的 76 个文件完全一致 |
| `NR_BUILD_STAMP` 变化导致缓存全失效 | 用原始戳 `0.0.0-unknown` 重编（`25D347B4`）后仍失败 → 排除 |

### 一个容易误判的点

`.spv` 文件与 `records/*.nrp` 的**文件名不是同一个 hash**：
- `records/<hash>.nrp` 的 `<hash>` 是它内嵌的 `spv_hash`（offset 8），对应的是**原始网络 SPIR-V**
- 磁盘上的 `.spv` 是 **shell 模板**（给驱动编译出容器用），本来就不该有对应 record

所以「用 .spv 的 hash 去 records 里找，发现 100% 找不到」是**正常现象**，不是缺模板。
真正缺模板的是 `*_grade_accel`——它们连 shell 都没有，走的是「无模板」分支。

---

## 五、验证用工具

都在 `scratch\aco_test\`：

| 程序 | 用途 |
|---|---|
| `pso_layout_probe.cpp` | 从 SPIR-V 自动解析 descriptor 绑定，测 `CAPTURE_DATA` 是否能成功 |
| `pso_capture_matrix.cpp` | 测 capture 标志与其它 pNext 链（subgroup size / robustness）的组合 |
| `aco_record_check.cpp` | 检查哪些 shader 有/没有 ACO record |
| `record_hash_dump.cpp` | 解析所有 `.nrp` 的内嵌 `spv_hash` |
| `pipeline_binary_probe.cpp` | 最简 capture 探测 |

---

## 六、最终状态

| 项 | 值 |
|---|---|
| ACO Mode | ✅ 正常运行 |
| 网络 | ✅ `CC_SMALL_FP8_OPTIMIZED`（layers: quality） |
| 网络构建 | 1.6 s |
| 显存 | 8072 MiB（预算 15207 MiB） |
| 运行 | 1466 次评估，零错误 |
| forwarder DLL | `25D347B4`（10,225,708 B，含边缘软化 + 原构建戳） |
| 层 DLL | `914B9D96`（未改） |

---

*报告生成：2026-12-01*
