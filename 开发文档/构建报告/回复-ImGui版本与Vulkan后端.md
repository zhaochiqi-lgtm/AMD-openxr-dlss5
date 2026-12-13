# 回复：ImGui 版本答案是 1.92.9b

## 一、直接答案

**用 ImGui `v1.92.9b`。**

我逐条核对了源码里用到的每一个 ImGui API，并对 GitHub 上三个候选版本做了实测比对：

| API | 1.91.9b | **1.92.9b** | 1.93.1 |
|---|---|---|---|
| `ImFont::IsGlyphInFont` | ❌ | ✅ | ✅ |
| `ImGuiChildFlags_Borders` | ✅ | ✅ | ✅ |
| `ImGuiChildFlags_AutoResizeY` | ✅ | ✅ | ✅ |
| `ImGuiSliderFlags_AlwaysClamp` | ✅ | ✅ | ✅ |
| `ImGuiHoveredFlags_AllowWhenDisabled` | ✅ | ✅ | ✅ |
| `ImGui_ImplDX12_InitInfo` + `SrvDescriptorAllocFn/FreeFn` | ✅ | ✅ | ✅ |
| `ImGui_ImplVulkan_InitInfo::ApiVersion` | ? | ✅ | ✅ |

**1.91.9b 缺 `IsGlyphInFont`**——这就是你卡住的原因。

安装：

```bash
cd /data/biaoshu/ofxr-build/toolchain
rm -rf imgui-nr
git clone --depth 1 --branch v1.92.9b https://github.com/ocornut/imgui.git imgui-nr
cd imgui-nr
# 新版把后端放在 backends/，构建脚本期望在根目录
cp backends/imgui_impl_dx11.cpp backends/imgui_impl_dx11.h \
   backends/imgui_impl_dx12.cpp backends/imgui_impl_dx12.h \
   backends/imgui_impl_vulkan.cpp backends/imgui_impl_vulkan.h .
ls imgui_impl_dx11.cpp imgui_impl_dx12.cpp imgui_impl_vulkan.cpp
```

> 注意：**`imgui_impl_vulkan.cpp` 也要复制**，原因见下面第二节。

---

## 二、我又发现构建脚本两个缺陷（已修复）

### 缺陷 1：Vulkan 后端没编

`nr_pe_menu.cpp` 第 27 行 `#include "imgui_impl_vulkan.h"`，而且文件里有 **52 处** Vulkan 相关代码
（`nr::pe::vkdevice::gpu_name()`、`vulkan_present()`、`VkSwapchainKHR` 等）。

但 `build_optiscaler_nr.sh` 的循环里**只编了 dx11**：

```bash
for unit in imgui imgui_draw imgui_tables imgui_widgets imgui_impl_dx11; do   ← 少了 vulkan
```

`build_asi.sh` 是对的（含 `imgui_impl_vulkan`）。**已修复**：

```bash
for unit in imgui imgui_draw imgui_tables imgui_widgets imgui_impl_dx11 imgui_impl_vulkan; do
    par "$cxx" -std=c++17 -O2 -DNDEBUG -Itoolchain/Vulkan-Headers/include -I"$imgui" -c "$imgui/$unit.cpp" -o "$out/im_$unit.o"
done
```

注意加了 `-Itoolchain/Vulkan-Headers/include`（编 Vulkan 后端需要）。

### 缺陷 2：着色器与字体（上一轮已说）

`menu_compose_vert.h` / `menu_compose_frag.h` / `nr_menu_font.hpp` 三个生成物，
脚本原来都不生成。已全部补上。

---

## 三、新版 `dlssnr-src.zip` 包含全部修复

```
✅ windows/shaders/control/menu_compose.vert
✅ windows/shaders/control/menu_compose.frag
✅ nr_dlssnr_forwarder.cpp  + dlssnr_call_set_contract
✅ build_optiscaler_nr.sh   + glslang 生成菜单着色器头
✅ build_optiscaler_nr.sh   + 字体生成兜底
✅ build_optiscaler_nr.sh   + imgui_impl_vulkan 编译
```

**你只需要更新 `windows/build/build_optiscaler_nr.sh` 这一个文件**，其余你已经有了。

```bash
cd /data/biaoshu/ofxr-build
unzip -o dlssnr-src.zip 'windows/build/*'
sed -i 's/\r$//' windows/build/build_optiscaler_nr.sh
chmod +x windows/build/build_optiscaler_nr.sh
```

然后重新构建。

---

## 四、还需要确认 glslang

```bash
sudo apt install -y glslang-tools
which glslangValidator
```

如果 apt 装不了，也可以下载 Khronos 官方 release 解压到 `toolchain/glslang/bin/glslang`。

---

## 五、构建时可能遇到的下一批问题（预判）

按依赖顺序，接下来可能依次报：

| 报错 | 原因 | 解法 |
|---|---|---|
| `imgui_impl_vulkan.h: No such file` | 忘了复制 backends | 上面第一节的 cp 命令 |
| `undefined reference to ImGui_ImplVulkan_*` | .cpp 没编 | 用新脚本（已修） |
| `MinHook.h: No such file` | 路径 | 确认 `artifacts/ref/DLSS5-Feeder/external/minhook/include/MinHook.h` |
| `nr_menu_font.hpp` 相关 | 字体 | 新脚本会自动生成；或你保留已有的 |
| `undefined reference to vk*` 在最终链接 | 桩生成失败 | **贴日志给我**，这次是最后一次链接 |

---

## 六、你的进度很好

| 项 | 状态 |
|---|---|
| 环境（MinGW/glslang/python3） | ✅ |
| MinHook | ✅ |
| ImGui | ⚠️ 换成 1.92.9b |
| 着色器 | ✅ 新包已带 |
| 脚本 | ✅ 新包已修 |
| 工作目录 /data/biaoshu | ✅ |

**离成功很近了。** 编译已经能过到 `IsGlyphInFont` 那一步，说明前面几十个文件都编过了。

---

## 七、Clash 提醒（构建完再做）

`allow-lan: true` 和防火墙规则 `Clash-7897-LAN` 用完请恢复：

```powershell
# Windows 上
Remove-NetFirewallRule -Name "Clash-7897-LAN"
Copy-Item "path\to\clash-verge.yaml.bak-dsh-20261129-141603" "path\to\clash-verge.yaml" -Force
```
