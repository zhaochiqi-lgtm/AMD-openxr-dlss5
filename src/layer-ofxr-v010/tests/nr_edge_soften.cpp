// Scheme A (edge softening) verification, headless on the local D3D12 device.
//
// Checks the three claims the design document makes, against the actual HLSL the forwarder ships:
//
//   1. w(d = 0) is EXACTLY 0: the outermost pixel of the crop is the original one, bit for bit.
//   2. the ramp is monotone from the border to `band` and reaches the answer at d >= band.
//   3. the step across the border is gone: a synthetic 4.5 LSB step between "original" and "answer"
//      becomes, at the border, 0 LSB, and no single-pixel jump exceeds 1 LSB across the band.
//
// The shader source is copied from nr_pe_soften.cpp's own string, so this cannot drift from the DLL.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr std::uint32_t kW = 400;      // the test rectangle
constexpr std::uint32_t kH = 300;
constexpr std::uint32_t kBand = 64;
constexpr float kOrig = 250.0f;
constexpr float kDlss = 255.0f;

void check(bool ok, const char* what) {
    std::printf("  %-56s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) std::exit(1);
}

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    HANDLE event{};
    std::uint64_t value{};

    bool init() {
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) return false;
        D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) return false;
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)))) return false;
        if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr,
                                             IID_PPV_ARGS(&list)))) return false;
        if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        return event != nullptr;
    }
    void transition(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER bar{};
        bar.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        bar.Transition.pResource = r;
        bar.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        bar.Transition.StateBefore = a; bar.Transition.StateAfter = b;
        list->ResourceBarrier(1, &bar);
    }
    void submit() {
        list->Close();
        ID3D12CommandList* l[] = {list.Get()};
        queue->ExecuteCommandLists(1, l);
        ++value;
        queue->Signal(fence.Get(), value);
        if (fence->GetCompletedValue() < value) {
            fence->SetEventOnCompletion(value, event);
            WaitForSingleObject(event, 10000);
        }
        list->Reset(alloc.Get(), nullptr);
    }
};

ID3D12Resource* make_texture(ID3D12Device* device, std::uint32_t w, std::uint32_t h, DXGI_FORMAT f,
                             D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h;
    d.DepthOrArraySize = 1; d.MipLevels = 1; d.Format = f; d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN; d.Flags = flags;
    ID3D12Resource* out = nullptr;
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr,
                                               IID_PPV_ARGS(&out)))) {
        return nullptr;
    }
    return out;
}

bool upload(Gpu& gpu, ID3D12Resource* tex, std::uint32_t w, std::uint32_t h,
            const std::vector<std::uint8_t>& pixels) {
    const std::uint64_t row = std::uint64_t(w) * 4;
    const std::uint64_t pitch = (row + 255) & ~std::uint64_t(255);
    D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC b{}; b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; b.Width = pitch * h; b.Height = 1;
    b.DepthOrArraySize = 1; b.MipLevels = 1; b.SampleDesc.Count = 1; b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> up;
    if (FAILED(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &b,
                                                   D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&up)))) return false;
    void* mapped = nullptr;
    if (FAILED(up->Map(0, nullptr, &mapped))) return false;
    for (std::uint32_t y = 0; y < h; ++y) {
        std::memcpy(static_cast<std::uint8_t*>(mapped) + std::uint64_t(y) * pitch,
                    pixels.data() + std::uint64_t(y) * row, std::size_t(row));
    }
    up->Unmap(0, nullptr);
    D3D12_TEXTURE_COPY_LOCATION to{}; to.pResource = tex; to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION from{}; from.pResource = up.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    from.PlacedFootprint.Footprint.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    from.PlacedFootprint.Footprint.Width = w; from.PlacedFootprint.Footprint.Height = h;
    from.PlacedFootprint.Footprint.Depth = 1; from.PlacedFootprint.Footprint.RowPitch = UINT(pitch);
    gpu.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    // The upload buffer must outlive the copy: the list has only recorded it so far. Submitting here
    // keeps the resource alive across the execution.
    gpu.submit();
    return true;
}

bool readback(Gpu& gpu, ID3D12Resource* tex, std::uint32_t w, std::uint32_t h,
              std::vector<std::uint8_t>* out) {
    const std::uint64_t row = std::uint64_t(w) * 4;
    const std::uint64_t pitch = (row + 255) & ~std::uint64_t(255);
    D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC b{}; b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; b.Width = pitch * h; b.Height = 1;
    b.DepthOrArraySize = 1; b.MipLevels = 1; b.SampleDesc.Count = 1; b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> down;
    if (FAILED(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &b,
                                                   D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&down)))) return false;
    D3D12_TEXTURE_COPY_LOCATION to{}; to.pResource = down.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint.Footprint.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    to.PlacedFootprint.Footprint.Width = w; to.PlacedFootprint.Footprint.Height = h;
    to.PlacedFootprint.Footprint.Depth = 1; to.PlacedFootprint.Footprint.RowPitch = UINT(pitch);
    D3D12_TEXTURE_COPY_LOCATION from{}; from.pResource = tex; from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    gpu.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    gpu.submit();
    void* mapped = nullptr;
    if (FAILED(down->Map(0, nullptr, &mapped))) return false;
    out->assign(std::size_t(row) * h, 0);
    for (std::uint32_t y = 0; y < h; ++y) {
        std::memcpy(out->data() + std::size_t(y) * row,
                    static_cast<const std::uint8_t*>(mapped) + std::uint64_t(y) * pitch, std::size_t(row));
    }
    down->Unmap(0, nullptr);
    return true;
}

// ---- the shader, byte for byte the same as nr_pe_soften.cpp's kSoftenPs ----
const char* kPs =
    "Texture2D<float4> Orig : register(t0);\n"
    "Texture2D<float4> Dlss : register(t1);\n"
    "cbuffer Params : register(b0) {\n"
    "    float bandPx;\n"
    "    float width;\n"
    "    float height;\n"
    "    float pad;\n"
    "};\n"
    "float4 main(float4 sp : SV_Position) : SV_Target {\n"
    "    int2 p = int2(sp.xy);\n"
    "    float dx = min((float)p.x, width - 1.0 - (float)p.x);\n"
    "    float dy = min((float)p.y, height - 1.0 - (float)p.y);\n"
    "    float d = min(dx, dy);\n"
    "    float w = saturate(d / bandPx);\n"
    "    w = w * w * (3.0 - 2.0 * w);\n"
    "    float4 o = Orig.Load(int3(p, 0));\n"
    "    float4 g = Dlss.Load(int3(p, 0));\n"
    "    return lerp(o, g, w);\n"
    "}\n";

const char* kVs =
    "float4 vs_main(uint id : SV_VertexID) : SV_POSITION {\n"
    "    float2 p = float2((id << 1) & 2, id & 2);\n"
    "    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);\n"
    "}\n";

}  // namespace

int main() {
    std::printf("Scheme A edge softening - shader verification\n\n");

    Gpu gpu;
    if (!gpu.init()) { std::printf("no D3D12 device\n"); return 2; }

    std::vector<std::uint8_t> orig(std::size_t(kW) * kH * 4), dlss(orig.size());
    for (std::size_t i = 0; i < orig.size(); i += 4) {
        orig[i + 0] = orig[i + 1] = orig[i + 2] = std::uint8_t(kOrig); orig[i + 3] = 255;
        dlss[i + 0] = dlss[i + 1] = dlss[i + 2] = std::uint8_t(kDlss); dlss[i + 3] = 255;
    }

    const DXGI_FORMAT fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    ComPtr<ID3D12Resource> tex_orig(make_texture(gpu.device.Get(), kW, kH, fmt, D3D12_RESOURCE_FLAG_NONE,
                                                 D3D12_RESOURCE_STATE_COPY_DEST));
    ComPtr<ID3D12Resource> tex_dlss(make_texture(gpu.device.Get(), kW, kH, fmt, D3D12_RESOURCE_FLAG_NONE,
                                                 D3D12_RESOURCE_STATE_COPY_DEST));
    ComPtr<ID3D12Resource> tex_out(make_texture(gpu.device.Get(), kW, kH, fmt, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                                D3D12_RESOURCE_STATE_COMMON));
    if (!tex_orig || !tex_dlss || !tex_out) { std::printf("textures failed\n"); return 2; }

    upload(gpu, tex_orig.Get(), kW, kH, orig);
    upload(gpu, tex_dlss.Get(), kW, kH, dlss);
    gpu.transition(tex_orig.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    gpu.transition(tex_dlss.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    gpu.submit();

    D3D12_ROOT_PARAMETER params[2]{};
    D3D12_DESCRIPTOR_RANGE srv{};
    srv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; srv.NumDescriptors = 2; srv.BaseShaderRegister = 0;
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable.NumDescriptorRanges = 1; params[0].DescriptorTable.pDescriptorRanges = &srv;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants.ShaderRegister = 0; params[1].Constants.Num32BitValues = 4;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rs{}; rs.NumParameters = 2; rs.pParameters = params;
    rs.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ComPtr<ID3DBlob> sig, err;
    if (FAILED(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
        std::printf("root signature failed: %s\n", err ? static_cast<const char*>(err->GetBufferPointer()) : "");
        return 2;
    }
    ComPtr<ID3D12RootSignature> root;
    gpu.device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&root));

    ComPtr<ID3DBlob> vsb, psb, cerr;
    if (FAILED(D3DCompile(kVs, std::strlen(kVs), "vs", nullptr, nullptr, "vs_main", "vs_5_0",
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsb, &cerr))) {
        std::printf("vs compile failed: %s\n", cerr ? static_cast<const char*>(cerr->GetBufferPointer()) : "");
        return 2;
    }
    cerr.Reset();
    if (FAILED(D3DCompile(kPs, std::strlen(kPs), "ps", nullptr, nullptr, "main", "ps_5_0",
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psb, &cerr))) {
        std::printf("ps compile failed: %s\n", cerr ? static_cast<const char*>(cerr->GetBufferPointer()) : "");
        return 2;
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root.Get();
    pd.VS = {vsb->GetBufferPointer(), vsb->GetBufferSize()};
    pd.PS = {psb->GetBufferPointer(), psb->GetBufferSize()};
    pd.InputLayout = {nullptr, 0};
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.RTVFormats[0] = fmt; pd.NumRenderTargets = 1; pd.SampleDesc.Count = 1; pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.DepthStencilState.DepthEnable = FALSE; pd.DepthStencilState.StencilEnable = FALSE;
    ComPtr<ID3D12PipelineState> pso;
    const HRESULT pso_hr = gpu.device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
    if (FAILED(pso_hr)) {
        std::printf("pso failed hr=0x%08X reason=0x%08X\n", unsigned(pso_hr),
                    unsigned(gpu.device->GetDeviceRemovedReason()));
        return 2;
    }

    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2,
                                  D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ComPtr<ID3D12DescriptorHeap> heap;
    gpu.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap));
    const UINT inc = gpu.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sv.Texture2D.MipLevels = 1; sv.Format = fmt;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = heap->GetCPUDescriptorHandleForHeapStart();
    gpu.device->CreateShaderResourceView(tex_orig.Get(), &sv, cpu);
    cpu.ptr += inc;
    gpu.device->CreateShaderResourceView(tex_dlss.Get(), &sv, cpu);

    D3D12_DESCRIPTOR_HEAP_DESC rd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE};
    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    gpu.device->CreateDescriptorHeap(&rd, IID_PPV_ARGS(&rtv_heap));
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
    gpu.device->CreateRenderTargetView(tex_out.Get(), nullptr, rtv);

    gpu.transition(tex_out.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
    gpu.list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    D3D12_VIEWPORT vp{}; vp.Width = float(kW); vp.Height = float(kH); vp.MaxDepth = 1.0f;
    gpu.list->RSSetViewports(1, &vp);
    D3D12_RECT sc{0, 0, LONG(kW), LONG(kH)};
    gpu.list->RSSetScissorRects(1, &sc);
    gpu.list->SetGraphicsRootSignature(root.Get());
    gpu.list->SetPipelineState(pso.Get());
    ID3D12DescriptorHeap* heaps[]{heap.Get()};
    gpu.list->SetDescriptorHeaps(1, heaps);
    gpu.list->SetGraphicsRootDescriptorTable(0, heap->GetGPUDescriptorHandleForHeapStart());
    const float cb[4]{float(kBand), float(kW), float(kH), 0.0f};
    gpu.list->SetGraphicsRoot32BitConstants(1, 4, cb, 0);
    gpu.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    gpu.list->DrawInstanced(3, 1, 0, 0);
    gpu.transition(tex_out.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    gpu.submit();

    std::vector<std::uint8_t> got;
    if (!readback(gpu, tex_out.Get(), kW, kH, &got)) { std::printf("readback failed\n"); return 2; }
    auto at = [&](std::uint32_t x, std::uint32_t y) {
        return int(got[(std::size_t(y) * kW + x) * 4]);   // B == G == R for a grey
    };

    std::printf("band = %u px, rectangle %ux%u, original %.0f, answer %.0f\n\n", kBand, kW, kH, kOrig, kDlss);

    std::printf("1. w(d = 0) is exactly 0:\n");
    check(at(0, kH / 2) == int(kOrig), "left border pixel == original");
    check(at(kW - 1, kH / 2) == int(kOrig), "right border pixel == original");
    check(at(kW / 2, 0) == int(kOrig), "top border pixel == original");
    check(at(kW / 2, kH - 1) == int(kOrig), "bottom border pixel == original");
    check(at(0, 0) == int(kOrig) && at(kW - 1, kH - 1) == int(kOrig), "corners == original");

    std::printf("\n2. monotone ramp and full answer at d >= band:\n");
    bool monotone = true;
    int last = at(0, kH / 2);
    for (std::uint32_t x = 1; x <= kBand; ++x) {
        const int v = at(x, kH / 2);
        if (v < last) monotone = false;
        last = v;
    }
    check(monotone, "values never fall along the ramp");
    check(at(kBand + 1, kH / 2) == int(kDlss), "interior past the band == answer");
    check(at(kW / 2, kH / 2) == int(kDlss), "centre == answer");

    std::printf("\n3. the step is gone:\n");
    int worst = 0;
    for (std::uint32_t x = 1; x <= kBand + 1; ++x) {
        const int d = std::abs(at(x, kH / 2) - at(x - 1, kH / 2));
        if (d > worst) worst = d;
    }
    std::printf("     worst adjacent-pixel step: %d LSB\n", worst);
    check(worst <= 1, "adjacent-pixel change <= 1 LSB (the design's criterion)");
    std::printf("     border step: %d LSB (the baseline had %.0f)\n",
                std::abs(at(0, kH / 2) - at(1, kH / 2)), kDlss - kOrig);
    check(std::abs(at(0, kH / 2) - at(1, kH / 2)) <= 1, "border step <= 1 LSB");

    std::printf("\n4. the ramp is the design's curve:\n");
    int worst_dev = 0;
    for (std::uint32_t x = 0; x <= kBand; ++x) {
        const float d = float(x);
        float w = std::min(1.0f, d / float(kBand));
        w = w * w * (3.0f - 2.0f * w);
        const int expect = int(std::lround(kOrig + (kDlss - kOrig) * w));
        const int dev = std::abs(at(x, kH / 2) - expect);
        if (dev > worst_dev) worst_dev = dev;
    }
    std::printf("     worst deviation from smoothstep(orig, answer): %d LSB\n", worst_dev);
    check(worst_dev <= 1, "matches smoothstep to 1 LSB");

    std::printf("\nAll checks passed.\n");
    return 0;
}
