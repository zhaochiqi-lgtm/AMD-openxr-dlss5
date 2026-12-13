# 任务：编译 OFXR-BRIDGE 用的 AMD DLSSNR forwarder

## 一句话

在 Ubuntu 上用 MinGW 交叉编译一个 Windows DLL（`nvngx.dll_dlssnr.dll`），
它能让 OFXR-BRIDGE 在 **AMD 显卡**上跑 DLSS 5 神经渲染。

---

## 你会收到

一个压缩包 **`dlssnr-src.zip`**（8.3 MB），解压后：

```
src/
├─ windows/
│  ├─ src/          ← C++ 源码（已包含需要的补丁）
│  └─ build/        ← 构建脚本
│     ├─ build_optiscaler_nr.sh   ← 主构建脚本
│     ├─ arch/rdna4.sh
│     ├─ parallel.sh
│     └─ generate_device_chain.py
└─ toolchain/
   └─ Vulkan-Headers/            ← Vulkan 头文件
```

**源码已经打好补丁，不要改 C++ 代码。**

---

## 第 1 步：环境检查

```bash
which g++ gcc make git python3
g++ --version | head -1
python3 --version
df -h / | tail -1
```

缺 MinGW 就装：

```bash
sudo apt update
sudo apt install -y g++-mingw-w64-x86-64
```

装完确认：

```bash
x86_64-w64-mingw32-g++ --version | head -1
```

---

## 第 2 步：解压

```bash
mkdir -p ~/ofxr-build && cd ~/ofxr-build
unzip -q /path/to/dlssnr-src.zip
ls          # 应该看到 windows/ 和 toolchain/
```

> 之后所有命令都在 `~/ofxr-build` 下执行（即包含 `windows/` 的那一层）。

---

## 第 3 步：补两个依赖（源码包里没有）

### 3.1 MinHook

```bash
cd ~/ofxr-build
mkdir -p artifacts/ref/DLSS5-Feeder/external
cd artifacts/ref/DLSS5-Feeder/external
git clone --depth 1 https://github.com/TsudaKageyu/minhook.git
ls minhook/include/MinHook.h minhook/src/hook.c
```

### 3.2 ImGui

```bash
cd ~/ofxr-build/toolchain
git clone --depth 1 https://github.com/ocornut/imgui.git imgui-nr
ls imgui-nr/imgui.cpp imgui-nr/imgui_impl_dx11.cpp imgui-nr/imgui_impl_dx12.cpp
```

> 三个文件都必须存在，脚本会检查 `imgui_impl_dx12.cpp`。

---

## 第 4 步：构建

```bash
cd ~/ofxr-build
chmod +x windows/build/build_optiscaler_nr.sh
bash windows/build/build_optiscaler_nr.sh artifacts/windows/optiscaler 2>&1 | tee build.log
```

可能耗时 5–15 分钟。

**成功的话，末尾会这样**：

```
vulkan entry points resolved at run time: <N>
built in .../artifacts/windows/optiscaler:
  nvngx.dll_dlssnr.dll    <bytes>
  nvngx_dlssnr.dll        <bytes>
  _nvngx.dll              <bytes>
  dxgi-original.dll       <bytes>
  nr_present_probe.exe    <bytes>

forwarder exports (dlssnr_*): <N>
    dlssnr_call_create
    dlssnr_call_evaluate
    dlssnr_call_set_contract      ← 关键，必须有
    ...
```

---

## 第 5 步：验证并交付

```bash
cd ~/ofxr-build/artifacts/windows/optiscaler

# 1) 导出列表
x86_64-w64-mingw32-objdump -p nvngx.dll_dlssnr.dll | grep -o 'dlssnr_[A-Za-z0-9_]*' | sort -u

# 2) 文件大小
ls -l nvngx.dll_dlssnr.dll

# 3) 复制到共享目录（路径按实际情况调整）
cp nvngx.dll_dlssnr.dll /mnt/z/AI/002/ofxr/out/
```

**请把第 1 步和第 2 步的完整输出贴回来。**

---

## 必须包含的导出（OFXR 会解析这 9 个）

```
dlssnr_call_create
dlssnr_call_evaluate
dlssnr_call_release
dlssnr_call_set_extras
dlssnr_call_set_contract
dlssnr_call_set_float_slot
dlssnr_call_probe_float
dlssnr_call_last_init
dlssnr_call_last_create
```

如果少了任何一个，OFXR 会拒绝加载（它的 `NrForwarderContract.h` 里
`required_exports = 0x7f` 检查的就是这 7 个核心项 + 2 个附加项）。

---

## 构建失败时

**不要自己改 C++ 源码**，把 `build.log` 的最后 80 行贴给我。

常见问题对照：

| 现象 | 原因 | 处理 |
|---|---|---|
| `no mingw cross compiler` | MinGW 没装 | 第 1 步 |
| `missing reference headers: .../minhook` | MinHook 没克隆 | 第 3.1 步 |
| `missing .../imgui-nr` | ImGui 没克隆 | 第 3.2 步 |
| `undefined reference to 'vk...'` 出现在**第一次链接尝试** | 正常，脚本靠这个生成桩 | 等脚本继续跑 |
| 同样的错误出现在**最终链接** | 桩生成失败 | 贴日志给我 |
| `nr_graph refuses a shader directory` | 编译宏与 SPIR-V 不一致 | 贴日志给我 |
| `Killed` / OOM | 并行度太高 | `NR_JOBS=2 bash windows/build/...` |
| `python3: command not found` | 缺 python3 | `sudo apt install -y python3` |

---

## 补充说明

**这是什么**：DLSSNR-AMD 的 forwarder，把 NVIDIA 的 `nvngx_dlssnr.dll` ABI
（`dlssnr_call_*` 系列导出）实现成我们自己的 Vulkan 网络后端。
OFXR-BRIDGE 按名字加载它，以为在调 NVIDIA 的模型，实际跑的是 AMD 版。

**为什么在 Linux 编**：官方构建脚本是 Linux + MinGW 交叉编译，Windows 上没有这套工具链。

**产物给谁用**：放到 OFXR-BRIDGE 的 `ofxr\` 目录，替换它自带的 15 KB stub。
