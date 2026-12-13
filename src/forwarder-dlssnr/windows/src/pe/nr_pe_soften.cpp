// See nr_pe_soften.hpp.

#include "nr_pe_soften.hpp"

#include "nr_d3dcompiler.hpp"
#include "nr_pe_log.hpp"

#include <windows.h>

#include <cstdio>
#include <cstdlib>

namespace nr::pe {
namespace {

// MinGW's d3dcompiler.h does not carry the flag; the number is fixed by the D3DCompiler ABI.
#ifndef D3DCOMPILE_OPTIMIZATION_LEVEL3
#define D3DCOMPILE_OPTIMIZATION_LEVEL3 (3 << 12)
#endif

bool failed(HRESULT hr, const char* what, std::string* error) {
    if (SUCCEEDED(hr)) {
        return false;
    }
    char text[192]{};
    std::snprintf(text, sizeof text, "%s failed (hr=0x%08lX)", what, static_cast<unsigned long>(hr));
    if (error) {
        *error = text;
    }
    return true;
}

void transition(ID3D12GraphicsCommandList* cmd, ID3D12Resource* resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    if (before == after || resource == nullptr) {
        return;
    }
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    cmd->ResourceBarrier(1, &barrier);
}

void copy_rect(ID3D12GraphicsCommandList* cmd, ID3D12Resource* src, std::uint32_t src_x,
               std::uint32_t src_y, ID3D12Resource* dst, std::uint32_t dst_x, std::uint32_t dst_y,
               std::uint32_t w, std::uint32_t h) {
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = src;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    from.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = dst;
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    to.SubresourceIndex = 0;

    D3D12_BOX box{};
    box.left = src_x;
    box.top = src_y;
    box.front = 0;
    box.right = src_x + w;
    box.bottom = src_y + h;
    box.back = 1;

    cmd->CopyTextureRegion(&to, dst_x, dst_y, 0, &from, &box);
}

// The blend, as HLSL compiled at first use by the system's d3dcompiler_47 (nr_d3dcompiler.hpp) - the
// same rule the depth copy and the NR Control menu already follow, and one fewer build step than an
// fxc-compiled CSO embedded at link time.
//
// Both textures are loaded 1:1 at the pixel's own texel: no sampler, nothing interpolated. The
// parameters arrive as ONE float4 rather than four scalars: with separate scalars the compiler's
// packing of `cbuffer` against a root signature's 32-bit constants is not what it looks like (the
// width read back as 0 in the frame test), while float4 maps to exactly the four constants set.
// `w` is computed from the pixel's index in the rectangle - SV_Position is the pixel centre, so the
// int cast is the index - which makes d = 0 on the outermost pixel exactly, not 0.5. That is the
// design's guarantee: the border pixel is the original value, not "nearly" it.
const char kSoftenPs[] =
    "Texture2D<float4> Orig : register(t0);\n"
    "Texture2D<float4> Dlss : register(t1);\n"
    "cbuffer Params : register(b0) { float4 params; };\n"
    "float4 main(float4 sp : SV_Position) : SV_Target {\n"
    "    int2 p = int2(sp.xy);\n"
    "    float dx = min((float)p.x, params.y - 1.0 - (float)p.x);\n"
    "    float dy = min((float)p.y, params.z - 1.0 - (float)p.y);\n"
    "    float d = min(dx, dy);\n"
    "    float w = saturate(d / params.x);\n"
    "    w = w * w * (3.0 - 2.0 * w);\n"
    "    float4 o = Orig.Load(int3(p, 0));\n"
    "    float4 g = Dlss.Load(int3(p, 0));\n"
    "    return lerp(o, g, w);\n"
    "}\n";

// Three vertices covering the viewport: (-1,-1) (3,-1) (-1,3). No vertex buffer.
const char kSoftenVs[] =
    "float4 vs_main(uint id : SV_VertexID) : SV_POSITION {\n"
    "    float2 p = float2((id << 1) & 2, id & 2);\n"
    "    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);\n"
    "}\n";

ID3DBlob* compile(const char* source, std::size_t size, const char* entry, const char* model,
                  const char* what, std::string* error) {
    const PFN_D3DCompile47 fn = system_d3dcompile();
    if (!fn) {
        *error = "d3dcompiler_47.dll (D3DCompile) is not available";
        return nullptr;
    }
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    const HRESULT hr = fn(source, size, "nr_edge_soften", nullptr, nullptr, entry, model,
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (FAILED(hr) || !code) {
        *error = what;
        *error += " did not compile";
        if (errors) {
            *error += ": ";
            *error += static_cast<const char*>(errors->GetBufferPointer());
        }
        if (errors) errors->Release();
        if (code) code->Release();
        return nullptr;
    }
    if (errors) errors->Release();
    return code;
}

}  // namespace

struct EdgeSoften::Impl {
    ID3D12Device* device{};
    std::uint32_t width{}, height{};
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
    std::uint32_t band{};
    bool ok{};

    ID3D12RootSignature* root{};
    ID3D12PipelineState* pso{};

    // The picture before the network, and the blend's result. Both are the twin's format.
    ID3D12Resource* orig{};
    ID3D12Resource* blend{};

    // The states the two scratch textures are actually in on the GPU, so each frame's barrier is
    // legal. A wrong StateBefore silently drops the copy on this driver, which is how the previous
    // feather left a black periphery: it is tracked, not assumed.
    D3D12_RESOURCE_STATES orig_state{D3D12_RESOURCE_STATE_COMMON};
    D3D12_RESOURCE_STATES blend_state{D3D12_RESOURCE_STATE_COMMON};

    // Two SRVs (orig, answer) per slot, in a ring. A pair is written on the CPU while the previous
    // frames' draws may still be queued, and the answer is a different twin after a swapchain
    // recreate: sharing one pair let an in-flight draw read the new twin. The ring is deeper than
    // any GPU queue of frames.
    static constexpr std::size_t kSlots = 8;
    ID3D12DescriptorHeap* srv_heap{};
    D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu{};
    std::size_t srv_slot{};

    std::string error;

    ID3D12Resource* make_texture(const char* what) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;

        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = width;
        desc.Height = height;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        // ALLOW_RENDER_TARGET for the blend target; orig is only copied into and sampled, but the
        // same flag costs nothing and keeps one description for both.
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

        ID3D12Resource* out = nullptr;
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                   D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                   IID_PPV_ARGS(&out)))) {
            char text[160]{};
            std::snprintf(text, sizeof text, "%s (%ux%u) could not be created", what, width, height);
            error = text;
            return nullptr;
        }
        return out;
    }

    bool create_root() {
        D3D12_ROOT_PARAMETER params[2]{};

        D3D12_DESCRIPTOR_RANGE srv{};
        srv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srv.NumDescriptors = 2;   // orig, answer
        srv.BaseShaderRegister = 0;
        srv.OffsetInDescriptorsFromTableStart = 0;

        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable.NumDescriptorRanges = 1;
        params[0].DescriptorTable.pDescriptorRanges = &srv;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants.ShaderRegister = 0;
        params[1].Constants.Num32BitValues = 4;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC desc{};
        desc.NumParameters = 2;
        desc.pParameters = params;
        desc.NumStaticSamplers = 0;
        desc.pStaticSamplers = nullptr;
        desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ID3DBlob* blob = nullptr;
        ID3DBlob* errors = nullptr;
        HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
        if (SUCCEEDED(hr)) {
            hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                             IID_PPV_ARGS(&root));
        }
        if (errors) errors->Release();
        if (blob) blob->Release();
        return !failed(hr, "the edge soften root signature", &error);
    }

    bool create_pipeline() {
        ID3DBlob* vs = compile(kSoftenVs, sizeof kSoftenVs - 1, "vs_main", "vs_5_0",
                               "the edge soften vertex shader", &error);
        if (!vs) {
            return false;
        }
        ID3DBlob* ps = compile(kSoftenPs, sizeof kSoftenPs - 1, "main", "ps_5_0",
                               "the edge soften pixel shader", &error);
        if (!ps) {
            vs->Release();
            return false;
        }
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root;
        pd.VS.pShaderBytecode = vs->GetBufferPointer();
        pd.VS.BytecodeLength = vs->GetBufferSize();
        pd.PS.pShaderBytecode = ps->GetBufferPointer();
        pd.PS.BytecodeLength = ps->GetBufferSize();
        pd.InputLayout = {nullptr, 0};
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.RTVFormats[0] = format;
        pd.NumRenderTargets = 1;
        pd.SampleDesc.Count = 1;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        // The pixel shader writes the final value; no blending against what is there.
        pd.BlendState.RenderTarget[0].BlendEnable = FALSE;
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.DepthStencilState.DepthEnable = FALSE;
        pd.DepthStencilState.StencilEnable = FALSE;
        const HRESULT hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
        vs->Release();
        ps->Release();
        return !failed(hr, "the edge soften pipeline", &error);
    }

    bool create_heap() {
        D3D12_DESCRIPTOR_HEAP_DESC srv{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                                       UINT(2 * kSlots),
                                       D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
        if (failed(device->CreateDescriptorHeap(&srv, IID_PPV_ARGS(&srv_heap)),
                   "the edge soften SRV heap", &error)) {
            return false;
        }
        srv_cpu = srv_heap->GetCPUDescriptorHandleForHeapStart();
        srv_gpu = srv_heap->GetGPUDescriptorHandleForHeapStart();
        return true;
    }
};

EdgeSoften::EdgeSoften() : impl_(std::make_unique<Impl>()) {}
EdgeSoften::~EdgeSoften() { reset(); }

std::uint32_t EdgeSoften::configured_band() {
    // nr_fovea.txt line 8. The layer reads the file's first seven lines and ignores the rest, so the
    // band lives here without the layer's own feather (line 4) having to be on - it must not be: that
    // mask path is the one that never worked (v5).
    static const std::uint32_t value = [] {
        std::uint32_t out = 0;
        const std::string folder = module_folder();
        if (folder.empty()) {
            return out;
        }
        const std::string path = folder + "\\nr_fovea.txt";
        if (FILE* file = std::fopen(path.c_str(), "r")) {
            char lines[8][64] = {};
            int got = 0;
            while (got < 8 && std::fgets(lines[got], sizeof lines[got], file) != nullptr) {
                ++got;
            }
            std::fclose(file);
            if (got >= 8) {
                const int parsed = std::atoi(lines[7]);
                if (parsed > 0) out = static_cast<std::uint32_t>(parsed);
            }
        }
        char text[32]{};
        const DWORD n = GetEnvironmentVariableA("NR_SOFTEN_BAND", text, sizeof text);
        if (n > 0 && n < sizeof text) {
            const int parsed = std::atoi(text);
            if (parsed >= 0) out = static_cast<std::uint32_t>(parsed);
        }
        return out;
    }();
    return value;
}

bool EdgeSoften::ensure(ID3D12Device* device, std::uint32_t w, std::uint32_t h, DXGI_FORMAT format,
                        std::uint32_t band, std::string* error) {
    if (impl_ == nullptr || device == nullptr || w == 0 || h == 0 || format == DXGI_FORMAT_UNKNOWN) {
        if (error) *error = "the edge soften needs a device, an extent and a format";
        return false;
    }
    if (band == 0) {
        if (error) *error = "the edge soften band is zero";
        return false;
    }
    Impl& impl = *impl_;
    // A band wider than half the shorter side would leave no pixel at full strength; the design
    // document asks for exactly this clamp.
    const std::uint32_t limit = (w < h ? w : h) / 2;
    if (band > limit) band = limit;
    if (band == 0) {
        if (error) *error = "the edge soften band is zero after the clamp";
        return false;
    }
    if (impl.ok && impl.device == device && impl.width == w && impl.height == h &&
        impl.format == format && impl.band == band) {
        return true;
    }
    reset();
    impl.device = device;
    impl.width = w;
    impl.height = h;
    impl.format = format;
    impl.band = band;

    impl.orig = impl.make_texture("the edge soften's original picture");
    impl.blend = impl.make_texture("the edge soften's blend");
    if (!impl.orig || !impl.blend || !impl.create_root() || !impl.create_pipeline() ||
        !impl.create_heap()) {
        if (error) *error = impl.error;
        reset();
        return false;
    }
    impl.ok = true;
    return true;
}

bool EdgeSoften::ready() const noexcept { return impl_ != nullptr && impl_->ok; }

std::uint32_t EdgeSoften::width() const noexcept { return impl_ != nullptr ? impl_->width : 0; }
std::uint32_t EdgeSoften::height() const noexcept { return impl_ != nullptr ? impl_->height : 0; }
DXGI_FORMAT EdgeSoften::format() const noexcept {
    return impl_ != nullptr ? impl_->format : DXGI_FORMAT_UNKNOWN;
}
ID3D12Resource* EdgeSoften::blended() const noexcept {
    return impl_ != nullptr ? impl_->blend : nullptr;
}

bool EdgeSoften::record_capture(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target,
                                D3D12_RESOURCE_STATES state, std::uint32_t x, std::uint32_t y,
                                std::uint32_t w, std::uint32_t h) {
    if (impl_ == nullptr || !impl_->ok || cmd == nullptr || target == nullptr) {
        return false;
    }
    Impl& impl = *impl_;
    if (w != impl.width || h != impl.height) {
        impl.error = "the capture rectangle does not match the soften's extent";
        return false;
    }
    // Whatever state the caller has the swapchain in, the copy reads it and puts it back.
    transition(cmd, target, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    transition(cmd, impl.orig, impl.orig_state, D3D12_RESOURCE_STATE_COPY_DEST);
    copy_rect(cmd, target, x, y, impl.orig, 0, 0, w, h);
    transition(cmd, impl.orig, D3D12_RESOURCE_STATE_COPY_DEST,
               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    transition(cmd, target, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
    impl.orig_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    return true;
}

bool EdgeSoften::record_blend(ID3D12GraphicsCommandList* cmd, ID3D12Resource* answer,
                              D3D12_RESOURCE_STATES answer_state) {
    if (impl_ == nullptr || !impl_->ok || cmd == nullptr || answer == nullptr) {
        return false;
    }
    Impl& impl = *impl_;
    // Its own RTV heap first: a heap is cheap and it keeps the descriptor's lifetime obvious. Made
    // BEFORE anything is recorded, so a failure here leaves the command list exactly as it came in
    // (a half-recorded answer transition would make the bridge's own barrier illegal).
    D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1,
                                        D3D12_DESCRIPTOR_HEAP_FLAG_NONE};
    ID3D12DescriptorHeap* rtv_heap = nullptr;
    if (FAILED(impl.device->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&rtv_heap)))) {
        impl.error = "could not create the edge soften RTV heap";
        return false;
    }
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_RENDER_TARGET_VIEW_DESC rtvd{};
    rtvd.Format = impl.format;
    rtvd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    impl.device->CreateRenderTargetView(impl.blend, &rtvd, rtv);

    // The answer (the bridge's twin) is a copy source here; it becomes a pixel-shader read for the
    // draw and is put back, so the bridge's own COPY_SOURCE -> COMMON transition stays legal.
    transition(cmd, answer, answer_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Texture2D.MipLevels = 1;
    srv.Format = impl.format;
    const UINT inc = impl.device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const std::size_t slot = impl.srv_slot++ % Impl::kSlots;
    D3D12_CPU_DESCRIPTOR_HANDLE first = impl.srv_cpu;
    first.ptr += SIZE_T(slot) * 2 * inc;
    impl.device->CreateShaderResourceView(impl.orig, &srv, first);
    D3D12_CPU_DESCRIPTOR_HANDLE second = first;
    second.ptr += inc;
    impl.device->CreateShaderResourceView(answer, &srv, second);

    transition(cmd, impl.blend, impl.blend_state, D3D12_RESOURCE_STATE_RENDER_TARGET);

    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    D3D12_VIEWPORT viewport{};
    viewport.Width = float(impl.width);
    viewport.Height = float(impl.height);
    viewport.MaxDepth = 1.0f;
    cmd->RSSetViewports(1, &viewport);
    D3D12_RECT scissor{0, 0, LONG(impl.width), LONG(impl.height)};
    cmd->RSSetScissorRects(1, &scissor);

    cmd->SetGraphicsRootSignature(impl.root);
    cmd->SetPipelineState(impl.pso);
    ID3D12DescriptorHeap* heaps[]{impl.srv_heap};
    cmd->SetDescriptorHeaps(1, heaps);
    D3D12_GPU_DESCRIPTOR_HANDLE table = impl.srv_gpu;
    table.ptr += UINT64(slot) * 2 * inc;
    cmd->SetGraphicsRootDescriptorTable(0, table);
    const float params[4]{float(impl.band), float(impl.width), float(impl.height), 0.0f};
    cmd->SetGraphicsRoot32BitConstants(1, 4, params, 0);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->DrawInstanced(3, 1, 0, 0);

    rtv_heap->Release();

    transition(cmd, impl.blend, D3D12_RESOURCE_STATE_RENDER_TARGET,
               D3D12_RESOURCE_STATE_COPY_SOURCE);
    impl.blend_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
    transition(cmd, answer, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, answer_state);
    return true;
}

const std::string& EdgeSoften::last_error() const noexcept {
    static const std::string empty;
    return impl_ != nullptr ? impl_->error : empty;
}

void EdgeSoften::reset() {
    if (impl_ == nullptr) {
        return;
    }
    Impl& impl = *impl_;
    if (impl.pso) impl.pso->Release();
    if (impl.root) impl.root->Release();
    if (impl.orig) impl.orig->Release();
    if (impl.blend) impl.blend->Release();
    if (impl.srv_heap) impl.srv_heap->Release();
    impl = Impl{};
}

}  // namespace nr::pe
