#!/usr/bin/env bash
# The three DLLs that give an OptiScaler DLSS-NR fork an AMD backend, cross-compiled to PE.
#
#   _nvngx.dll             the NGX core. Two jobs: the capability parameter block every fork needs,
#                          and feature 18 itself -- wilsjo2 >= 0.8.1 loads no forwarder and calls
#                          NVSDK_NGX_D3D12_CreateFeature(cmd, 18, params, &handle) straight into this.
#                          This is the DLL [Libraries] NvngxPath points at.
#   nvngx.dll_dlssnr.dll   the 28-export forwarder, for Dagherbou's lineage, which loads it beside
#                          itself and calls dlssnr_call_* / dlssnr_vk_*.
#   nvngx_dlssnr.dll       a byte copy of the forwarder; the older fork checks this file exists before
#                          it will create a feature at all (DlssNr_Dx12.cpp looks for the "snippet"
#                          beside itself or the executable and fails with "nvngx_dlssnr.dll was not
#                          found" if it is missing). Nothing loads it -- no snippet is ever resolved.
#
# All three share windows/src/pe/nr_dlssnr_model.cpp, which is the model: one nr::pe::Session per graphics
# API, the feature handles, the history rule and the control mapping. The two entry points cannot
# drift because there is only one body between them.
#
# OptiScaler itself is not built here and is not modified. Compile flags, include paths and the
# Vulkan lazy-import trick are lifted from windows/build/build_package.sh, which is the PE build
# this shares every object with below the ABI layer.
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."

arch=${NR_ARCH:-x86_64}
case "$arch" in x86_64|i686) ;; *) echo "NR_ARCH must be x86_64 or i686" >&2; exit 2;; esac
if [[ "$arch" == i686 ]]; then default_out=artifacts/windows/optiscaler32; else default_out=artifacts/windows/optiscaler; fi
out=$(realpath -m -- "${1:-$default_out}")
case "$out" in "$(pwd)"/*) ;; *) echo 'build directory must be in the project' >&2; exit 2;; esac
mkdir -p -- "$out"

cxx=${NR_MINGW:-$arch-w64-mingw32-g++}
cc=${NR_MINGW_CC:-$arch-w64-mingw32-gcc}
objdump=${NR_OBJDUMP:-$arch-w64-mingw32-objdump}
command -v "$cxx" >/dev/null || { echo "no mingw cross compiler ($cxx)" >&2; exit 1; }

minhook=artifacts/ref/DLSS5-Feeder/external/minhook
[[ -d "$minhook" ]] || { echo "missing reference headers: $minhook" >&2; exit 1; }
[[ -d toolchain/Vulkan-Headers/include ]] || { echo "missing toolchain/Vulkan-Headers" >&2; exit 1; }

# Same flag set as the game module: these objects are the same code, and building them twice with
# different flags is how two builds of one network start disagreeing.
# pNext sizes for the device watcher, which adds the network's features to the game's device.
python3 windows/build/generate_device_chain.py toolchain/Vulkan-Headers "$out/nr_device_chain_sizes.hpp"
# The version the DLL was built from (version.sh), printed in the first line of its log. Without it there is no
# way to tell from a game whether a fix is in the binary that ran.
stamp=$(bash windows/build/version.sh)
common=(-std=c++17 -O2 -DNDEBUG -DNR_BUILD_STAMP="\"$stamp\"" -Itoolchain/Vulkan-Headers/include -Iwindows/src -Iwindows/src/core -Iwindows/src/pe -I"$out")
[[ "${NR_INT4:-1}" == 1 ]] && common+=(-DNR_INT4=1)

# The network the package ships (windows/build/arch/rdna4.sh): the host must be built
# with the same constants as the shaders in dlssnr-amd/shaders.
source windows/build/arch/rdna4.sh
source windows/build/parallel.sh
par "$cxx" "${common[@]}" "${NR_PRODUCT_DEFINES[@]}" -c windows/src/core/nr_runtime.cpp -o "$out/nr_runtime.o"
par "$cxx" "${common[@]}" -c windows/src/core/nr_native_plan.cpp -o "$out/nr_native_plan.o"
par "$cxx" "${common[@]}" -c windows/src/core/nr_renodx.cpp -o "$out/nr_renodx.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_pe_log.cpp -o "$out/log.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_pe_crash.cpp -o "$out/crash.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_pe_interop.cpp -o "$out/interop.o"
par "$cxx" "${common[@]}" -I"$minhook/include" -c windows/src/pe/nr_pe_vkdevice.cpp -o "$out/vkdevice.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_pe_session.cpp -o "$out/session.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_pe_bridge.cpp -o "$out/bridge.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_pe_d3d12split.cpp -o "$out/d3d12split.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_pe_soften.cpp -o "$out/soften.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_pe_config.cpp -o "$out/config.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_dlssnr_model.cpp -o "$out/model.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_pe_renodx_route.cpp -o "$out/renodx_route.o"
par "$cxx" "${common[@]}" -I"$minhook/include" -c windows/src/pe/nr_pe_control.cpp -o "$out/control.o"
# NR Control (End), drawn by the DLL over the game's swap chain: ImGui with its D3D11 and D3D12 backends.
imgui=${NR_IMGUI_ROOT:-toolchain/imgui-nr}
[[ -f "$imgui/imgui_impl_dx12.cpp" ]] || { echo "missing $imgui (ImGui with its D3D backends)" >&2; exit 1; }
# nr_pe_menu.cpp includes two SPIR-V headers (kMenuComposeVert / kMenuComposeFrag) that this script used
# to assume someone else had already generated. build_asi.sh generates them for the ASI build; this one
# compiles the same menu and needs the same two files. Generated here from windows/shaders/control.
glslang=${NR_GLSLANG:-toolchain/glslang/bin/glslang}
if [[ ! -x "$glslang" ]]; then
    glslang=$(command -v glslangValidator || true)
fi
[[ -n "$glslang" && -x "$glslang" ]] || {
    echo "missing glslang (NR_GLSLANG=<path> or a glslangValidator on PATH)" >&2
    exit 1
}
[[ -f windows/shaders/control/menu_compose.vert ]] || { echo "missing windows/shaders/control/menu_compose.vert" >&2; exit 1; }
[[ -f windows/shaders/control/menu_compose.frag ]] || { echo "missing windows/shaders/control/menu_compose.frag" >&2; exit 1; }
"$glslang" -V --target-env vulkan1.0 --vn kMenuComposeVert windows/shaders/control/menu_compose.vert -o "$out/menu_compose_vert.h" > /dev/null
"$glslang" -V --target-env vulkan1.0 --vn kMenuComposeFrag windows/shaders/control/menu_compose.frag -o "$out/menu_compose_frag.h" > /dev/null
# The menu's font, embedded the same way build_asi.sh does it. Without a font the menu still builds (the
# header declares an empty glyph table) but draws nothing - and this script never generated it either.
font=${NR_FONT:-toolchain/Inter-Regular.ttf}
if [[ -f "$font" ]]; then
    python3 windows/build/embed_font.py "$font" "$out/nr_menu_font.hpp" kMenuFont
elif [[ ! -f "$out/nr_menu_font.hpp" ]]; then
    echo "note: no font at $font; the NR Control menu will draw nothing" >&2
    printf '#pragma once\nstatic const unsigned char kMenuFont[] = {0};\nstatic const unsigned int kMenuFontSize = 1;\n' > "$out/nr_menu_font.hpp"
fi
common+=(-I"$out")
par "$cxx" "${common[@]}" -I"$minhook/include" -I"$imgui" -Iwindows/src/ui -c windows/src/pe/nr_pe_menu.cpp -o "$out/menu.o"
for unit in imgui imgui_draw imgui_tables imgui_widgets imgui_impl_dx11 imgui_impl_vulkan; do
    par "$cxx" -std=c++17 -O2 -DNDEBUG -Itoolchain/Vulkan-Headers/include -I"$imgui" -c "$imgui/$unit.cpp" -o "$out/im_$unit.o"
done
par "$cxx" -std=c++17 -O2 -DNDEBUG -I"$imgui" -include windows/src/pe/mingw_d3d12_compat.h -c "$imgui/imgui_impl_dx12.cpp" \
    -o "$out/im_imgui_impl_dx12.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_screenshot.cpp -o "$out/screenshot.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_dlssnr_forwarder.cpp -o "$out/forwarder.o"
par "$cxx" "${common[@]}" -c windows/src/pe/nr_ngx_core.cpp -o "$out/ngx_core.o"
par "$cxx" "${common[@]}" -I"$minhook/include" -c windows/src/pe/nr_pe_optifix.cpp -o "$out/optifix.o"

# Objects the link needs that the original list left out: the VRAM ledger, the D3D12 passthrough
# (fell_back_recently), and the wilsjo2 ASI helpers the menu queries.
par "$cxx" "${common[@]}" -I"$minhook/include" -c windows/src/pe/nr_vram_ledger.cpp -o "$out/vram_ledger.o"
par "$cxx" "${common[@]}" -c windows/src/core/nr_frame_reuse.cpp -o "$out/nr_frame_reuse.o"
par "$cxx" "${common[@]}" -c windows/src/core/nr_wilsjo2.cpp -o "$out/nr_wilsjo2.o"
par "$cxx" "${common[@]}" -I"$minhook/include" -c windows/src/pe/nr_d3d12_direct_state.cpp -o "$out/d3d12_direct.o"
par "$cxx" "${common[@]}" -I"$minhook/include" -c windows/src/pe/nr_d3d12_passthrough.cpp -o "$out/d3d12_passthrough.o"
par "$cxx" "${common[@]}" -I"$minhook/include" -c windows/src/pe/nr_d3d12_passthrough_backend.cpp -o "$out/d3d12_passthrough_backend.o"
par "$cxx" "${common[@]}" -I"$minhook/include" -c windows/src/pe/nr_frame_reuse_d3d12.cpp -o "$out/frame_reuse_d3d12.o"
par "$cxx" "${common[@]}" -I"$minhook/include" -c windows/src/pe/nr_d3d12_passthrough_net.cpp -o "$out/d3d12_net.o"
par "$cxx" "${common[@]}" -I"$minhook/include" -c windows/src/pe/nr_renodx_d3d12.cpp -o "$out/renodx_d3d12.o"
par "$cxx" "${common[@]}" -I"$minhook/include" -c windows/src/pe/_dshshim/nr_asi_spatial_shim.cpp -o "$out/asi_wilsjo2.o"

# MinHook, for the device watcher the Vulkan path asks for a queue through.
for unit in hook buffer trampoline; do
    par "$cc" -O2 -I"$minhook/include" -I"$minhook/src" -c "$minhook/src/$unit.c" -o "$out/mh_$unit.o"
done
hde=hde64; [[ "$arch" == i686 ]] && hde=hde32
par "$cc" -O2 -I"$minhook/include" -I"$minhook/src" -c "$minhook/src/hde/$hde.c" -o "$out/mh_hde.o"
par_wait

ldflags=(-ld3d12 -ldxgi -lole32 -static -static-libgcc -static-libstdc++)
[[ "$arch" == i686 ]] && ldflags+=(-Wl,--kill-at)

# Vulkan is resolved at run time rather than imported, exactly as in build_package.sh: a static
# import of vulkan-1.dll forces winevulkan up before the game's graphics stack, which has killed a
# real game. This link is expected to fail; its failure is the input to the next step.
shared_objs=("$out/model.o" "$out/session.o" "$out/bridge.o" "$out/d3d12split.o" "$out/soften.o" "$out/config.o" "$out/interop.o" "$out/log.o" "$out/crash.o" "$out/vkdevice.o"
             "$out/nr_runtime.o" "$out/nr_native_plan.o" "$out/nr_renodx.o" "$out/renodx_route.o" "$out/control.o"
             "$out/menu.o" "$out"/im_*.o "$out/screenshot.o" "$out"/mh_*.o
             "$out/vram_ledger.o" "$out/d3d12_passthrough.o" "$out/asi_wilsjo2.o"
             "$out/nr_frame_reuse.o" "$out/nr_wilsjo2.o" "$out/d3d12_direct.o"
             "$out/d3d12_passthrough_backend.o"
             "$out/frame_reuse_d3d12.o" "$out/d3d12_net.o" "$out/renodx_d3d12.o")
forwarder_objs=("$out/forwarder.o" "${shared_objs[@]}")
core_objs=("$out/ngx_core.o" "$out/optifix.o" "${shared_objs[@]}")
# Vulkan is resolved at run time (windows/build/vulkan_lazy.sh): a static import of vulkan-1.dll
# would load the loader into every game before its own graphics stack.
bash windows/build/vulkan_lazy.sh "$out" \
    "$cxx" -shared "${forwarder_objs[@]}" "$out/ngx_core.o" "$out/optifix.o" "${ldflags[@]}"
count=$(grep -c "^    \.globl nr_vk_p_" "$out/vulkan_lazy.s" || true)
echo "vulkan entry points resolved at run time: $count"

"$cxx" -shared -o "$out/nvngx.dll_dlssnr.dll" \
    "${forwarder_objs[@]}" "$out/vulkan_lazy_s.o" "$out/vulkan_lazy_c.o" "${ldflags[@]}"

# The core is no longer a stub: it carries the same model, because wilsjo2's fork drives feature 18
# through it and loads nothing else.
"$cxx" -shared -o "$out/_nvngx.dll" \
    "${core_objs[@]}" "$out/vulkan_lazy_s.o" "$out/vulkan_lazy_c.o" "${ldflags[@]}"

# nr_present_probe.exe (dlssnr-amd\): finds DXGI's swap-chain methods for NR Control in a process of its own.
"$cxx" -std=c++17 -O2 -DNDEBUG -municode windows/src/pe/nr_present_probe.cpp -o "$out/nr_present_probe.exe" \
    -ldxgi -static -static-libgcc -static-libstdc++

# dxgi-original.dll: DXVK's DXGI for the game, the system's for the display driver's own
# presentation (windows/src/pe/nr_dxgi_split.cpp). Needs nothing but the log.
"$cxx" "${common[@]}" -c windows/src/pe/nr_dxgi_split.cpp -o "$out/dxgi_split.o"
"$cxx" -shared -o "$out/dxgi-original.dll" "$out/dxgi_split.o" "$out/log.o" -static -static-libgcc -static-libstdc++

# The presence check. Dagherbou's fork will not create a feature unless a file by this name sits
# beside it or the executable, because on NVIDIA that file is the model. Here it is the forwarder
# again, and nothing ever calls into it.
#
# wilsjo2's fork looks for the same name for a different reason: DlssNr_CompatibilityRuntime opens it
# with LoadLibraryExW and drives NVIDIA's own runtime through it, but ONLY if our CreateFeature(18)
# fails and returns no handle (DlssNr_Proxy.cpp:180). If that ever happened it would find our
# forwarder, which exports no NVSDK_NGX_D3D12_Init_Ext, and give up with "is missing required NR
# exports" -- preserving our failure rather than running an NVIDIA snippet on an AMD card. That is the
# safe outcome, and it is the second reason CreateFeature must succeed.
cp -- "$out/nvngx.dll_dlssnr.dll" "$out/nvngx_dlssnr.dll"

echo
echo "built in $out:"
for dll in nvngx.dll_dlssnr.dll nvngx_dlssnr.dll _nvngx.dll dxgi-original.dll nr_present_probe.exe; do
    printf '  %-24s %s bytes\n' "$dll" "$(stat -c %s "$out/$dll")"
done

echo
echo "forwarder exports (dlssnr_*): $("$objdump" -p "$out/nvngx.dll_dlssnr.dll" | grep -c 'dlssnr_')"
"$objdump" -p "$out/nvngx.dll_dlssnr.dll" | grep -o '\bdlssnr_[A-Za-z0-9_]*' | sort -u | sed 's/^/    /'
echo
echo "core exports (NVSDK_NGX_*): $("$objdump" -p "$out/_nvngx.dll" | grep -c 'NVSDK_NGX_')"
"$objdump" -p "$out/_nvngx.dll" | grep -o '\bNVSDK_NGX_[A-Za-z0-9_]*' | sort -u | sed 's/^/    /'
