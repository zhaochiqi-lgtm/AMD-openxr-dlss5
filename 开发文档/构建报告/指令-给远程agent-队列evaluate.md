# 任务：给 DLSSNR forwarder 加一个「队列级 evaluate」导出（第二次构建）

## 一句话

在上一版基础上，**再加一个导出函数 `dlssnr_call_evaluate_queue`**，它调用
`nr::pe::Session::run_d3d12_queue()`——一个已经存在、专门给「调用方只有 device 和 queue、
没有 command list」的宿主用的入口。

**只加一个导出，不改任何现有函数。**

---

## 先说上一版的结果（好消息）

ACO 修复**完全成功**。宿主日志里：

```
[nr] ACO Mode: the network runs ACO's machine code from ...\dlssnr-amd\aco
[nr] ACO network: pipeline binaries on AMD Radeon RX 9070 XT, 26.11.2 (LLPC)
[nr] graph build 1.37s: ... pipelines 0.25s ...
[nr] runtime 5400x2720 built in 1.44s
```

`needs ACO Mode` 的报错消失了，网络被正确选中并成功构建（也验证了 ACO 管线缓存生效：
首次 28.76s → 之后 1.37s）。

`dlssnr_call_set_contract` 那件事**不用管**：我核实过宿主只解析 4 个导出
（`dlssnr_call_create` / `_evaluate_v2` / `_release` / `_set_extras`），`set_contract` 不在其中。
是我上一份指令里的导出清单写错了，抱歉。

---

## 为什么还要改一次（现在的卡点）

宿主是 **OpenXR API layer**，它在 `xrReleaseSwapchainImage` 阶段能拿到**纹理**和
**游戏的 D3D12 队列**，但**拿不到游戏的 `ID3D12GraphicsCommandList`**。

而 `dlssnr_call_evaluate_v2` 走的是 `run_after()` → `bridge_finish()` → `split::cut()`，
要求把网络工作「切进游戏自己那条正在录制的 command list」。宿主只能传自己新建的 list，
那条 list 永远不会被任何队列执行，于是：

```
[nr] bridge: a recorded frame was not run; the network's history starts again
```

网络确实跑了（日志里 `-> ran`），但写回那半段没人执行，画面不变。

**`run_d3d12_queue` 正好解决这个**：它自己造 list、自己提交到传进来的 queue、
自己发信号，不依赖切分游戏 list。这正是 ReShade 路线（也只有 queue）在用的入口。

---

## 你会收到

压缩包 **`dlssnr-src-queue.zip`**（5.3 MB），与上次同结构：

```
windows/
├─ src/          <- C++ 源码（已打好 ACO + 队列 evaluate 两处补丁）
├─ shaders/
└─ build/
   ├─ build_optiscaler_nr.sh
   ├─ arch/rdna4.sh
   ├─ parallel.sh
   └─ generate_device_chain.py
toolchain/
└─ Vulkan-Headers/
```

> 上一版的工作目录 `~/ofxr-aco` 不用了，请用新包重新解压到新目录。

---

## 第 1 步：环境

和上次一样，复用即可：

```bash
which python3 x86_64-w64-mingw32-g++
x86_64-w64-mingw32-g++ --version | head -1
```

依赖（MinHook / ImGui / 字体 / shim）继续用上次的，不用重下。

---

## 第 2 步：解压

```bash
mkdir -p ~/ofxr-queue && cd ~/ofxr-queue
unzip -q /path/to/dlssnr-src-queue.zip
ls          # windows/ 和 toolchain/
```

---

## 第 3 步：源码已经打好补丁，**不要改任何代码**

压缩包里的源码**已经包含全部三处改动**，我这边已经改好并核对过：

| 文件 | 改动 |
|---|---|
| `windows/src/pe/nr_dlssnr_forwarder.cpp` | ① `#include "nr_pe_config.hpp"`（上次的 ACO 修复）<br>② `DllMain` 里 `nr::pe::configure_network(nr::pe::module_folder());`（上次的 ACO 修复）<br>③ 新增导出 `dlssnr_call_evaluate_queue`（本次） |
| `windows/src/pe/nr_dlssnr_model.hpp` | 新增 `int evaluate_d3d12_queue(...)` 声明 |
| `windows/src/pe/nr_dlssnr_model.cpp` | 新增 `evaluate_d3d12_queue(...)` 实现（调用 `Session::run_d3d12_queue`） |

`dlssnr_call_set_contract` 仍然没有——**这次是对的**，宿主只解析 4 个导出，不需要它。

**你只需要解压、补依赖、构建。**

---

## 第 4 步：依赖

与上次相同（MinHook、ImGui、字体、ASI shim）。上次的修补版
`build_optiscaler_nr.sh` 和新包的原始版差异仍在——**继续复用上次那份修补过的脚本**。

新包若还缺 `nr_pe_menu_vk.inl` 的 ImGui `PipelineInfoMain` API 适配，同样按上次补。

---

## 第 5 步：构建

```bash
cd ~/ofxr-queue
chmod +x windows/build/build_optiscaler_nr.sh
bash windows/build/build_optiscaler_nr.sh artifacts/windows/optiscaler 2>&1 | tee build.log
```

---

## 第 6 步：验证

```bash
cd ~/ofxr-queue/artifacts/windows/optiscaler

# 1) 导出列表：应有 29 个（上次 28 + 本次 1）
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep -o 'dlssnr_[A-Za-z0-9_]*' | sort -u

# 2) 必须能看到新导出
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep dlssnr_call_evaluate_queue

# 3) 确认 run_d3d12_queue 被链接进来（符号引用）
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep -c "run_d3d12_queue"

# 4) 大小与校验
ls -l nvngx.dll_dlssnr.dll
md5sum nvngx.dll_dlssnr.dll
```

**第 2 条能搜到 `dlssnr_call_evaluate_queue` 是最关键的验收条件。**
第 3 条如果返回 0 也正常（MinGW 符号可能被内联/本地化），以第 2 条为准。

### 交付

```bash
cp nvngx.dll_dlssnr.dll /mnt/z/AI/002/ofxr/out/
```

**请把第 1、2、4 条的输出贴回来。**

---

## 必须保留的导出（宿主只解析这 4 个）

```
dlssnr_call_create
dlssnr_call_evaluate_v2
dlssnr_call_release
dlssnr_call_set_extras
```

新增的 `dlssnr_call_evaluate_queue` 是第 5 个，宿主下一版会用。

---

## 构建失败时

| 现象 | 原因 | 处理 |
|---|---|---|
| `evaluate_d3d12_queue` 未声明 | 源码包不完整 | 告诉我，我重发包 |
| `run_d3d12_queue` 未声明 | `nr_pe_session.hpp` 没被包含 | 确认 `nr_dlssnr_model.cpp` 顶部已 include 它（它本来就有） |
| `D3D12QueueFrame` 不是 `Session` 的成员 | 拼写 | 它是 `nr::pe::Session::D3D12QueueFrame` |
| 其余同上次 | — | 贴 build.log |

---

## 补充说明

**`run_d3d12_queue` 是现成的**：它在 `nr_pe_session.cpp` 里，ReShade 路线一直在用。
它做的是：

```
s.next_own_list(device)              → 自己造一条 list
run_after(device, list, target, ...)  → 把网络工作录上去
list->Close()
queue->ExecuteCommandLists(1, &one)   → 提交到传进来的 queue
queue->Signal(s.own_lists_fence, ...) → 自己的 fence
```

不碰游戏任何 list，所以不存在「录了没人执行」。

**改动风险**：低。只新增一个导出，现有四个导出和 DllMain 一个字不动。
