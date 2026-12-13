// Scheme A softening: the full frame sequence over several frames, on the real D3D12 device.
//
// This is the check the earlier feather failed: run capture -> (stand-in for the network) -> blend ->
// copy back, again and again, and confirm the picture comes out right every frame. A wrong StateBefore
// does not fail loudly on D3D12; it drops the copy, and the frame silently keeps the old contents -
// which is exactly what a black periphery looked like.
//
// The swapchain is B8G8R8A8_UNORM_SRGB, which is what this game presents (DXGI format 91 in the
// forwarder's log), so the format chain is the real one: sRGB swapchain -> the twin's UNORM copy ->
// the blend -> back into the sRGB rectangle by a copy (which converts no values).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr std::uint32_t kEyeW = 640, kEyeH = 480, kCrop = 320, kBand = 64, kFrames = 4;
constexpr std::uint32_t kSwapW = 1280, kSwapH = 720;
constexpr std::uint32_t kCropX = 200, kCropY = 100;
constexpr int kOrig = 248;    // the eye before the network
constexpr int kDlss = 253;    // the network's answer: +5 LSB

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("  %-66s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++failures;
}

std::uint64_t row_pitch(std::uint32_t w) { return (std::uint64_t(w) * 4 + 255) & ~std::uint64_t(255); }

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
        if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list)))) return false;
        if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        return event != nullptr;
    }
    void barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        if (a == b || !r) return;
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

ID3D12Resource* texture(ID3D12Device* d, std::uint32_t w, std::uint32_t h, DXGI_FORMAT f,
                        D3D12_RESOURCE_FLAGS fl, D3D12_RESOURCE_STATES st) {
    D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{}; desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = w; desc.Height = h; desc.DepthOrArraySize = 1; desc.MipLevels = 1;
    desc.Format = f; desc.SampleDesc.Count = 1; desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN; desc.Flags = fl;
    ID3D12Resource* out = nullptr;
    return SUCCEEDED(d->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, st, nullptr, IID_PPV_ARGS(&out)))
               ? out : nullptr;
}

// Fill a whole texture with one grey value, through an upload buffer, and return with the texture in
// COPY_SOURCE (the state the caller asks for).
bool fill(Gpu& gpu, ID3D12Resource* tex, std::uint32_t w, std::uint32_t h, DXGI_FORMAT fmt,
          D3D12_RESOURCE_STATES after, int value) {
    const std::uint64_t pitch = row_pitch(w);
    D3D12_HEAP_PROPERTIES uh{}; uh.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC bd{}; bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = pitch * h; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
    bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> up;
    if (FAILED(gpu.device->CreateCommittedResource(&uh, D3D12_HEAP_FLAG_NONE, &bd,
                                                   D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&up))))
        return false;
    void* m = nullptr;
    if (FAILED(up->Map(0, nullptr, &m))) return false;
    for (std::uint32_t y = 0; y < h; ++y) {
        auto* p = static_cast<std::uint8_t*>(m) + std::uint64_t(y) * pitch;
        for (std::uint32_t x = 0; x < w; ++x) {
            p[x * 4 + 0] = p[x * 4 + 1] = p[x * 4 + 2] = std::uint8_t(value);
            p[x * 4 + 3] = 255;
        }
    }
    up->Unmap(0, nullptr);
    gpu.barrier(tex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION to{}; to.pResource = tex;
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION from{}; from.pResource = up.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    from.PlacedFootprint.Footprint.Format = fmt;
    from.PlacedFootprint.Footprint.Width = w; from.PlacedFootprint.Footprint.Height = h;
    from.PlacedFootprint.Footprint.Depth = 1; from.PlacedFootprint.Footprint.RowPitch = UINT(pitch);
    gpu.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    gpu.barrier(tex, D3D12_RESOURCE_STATE_COPY_DEST, after);
    gpu.submit();   // the upload buffer must outlive the copy
    return true;
}

const char* kPs =
    "Texture2D<float4> Orig : register(t0);\n"
    "Texture2D<float4> Dlss : register(t1);\n"
    "cbuffer Params : register(b0) { float bandPx; float width; float height; float pad; };\n"
    "float4 main(float4 sp : SV_Position) : SV_Target {\n"
    "    int2 p = int2(sp.xy);\n"
    "    float dx = min((float)p.x, width - 1.0 - (float)p.x);\n"
    "    float dy = min((float)p.y, height - 1.0 - (float)p.y);\n"
    "    float d = min(dx, dy);\n"
    "    float w = saturate(d / bandPx);\n"
    "    w = w * w * (3.0 - 2.0 * w);\n"
    "    return lerp(Orig.Load(int3(p, 0)), Dlss.Load(int3(p, 0)), w);\n"
    "}\n";
const char* kVs =
    "float4 vs_main(uint id : SV_VertexID) : SV_POSITION {\n"
    "    float2 p = float2((id << 1) & 2, id & 2);\n"
    "    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);\n"
    "}\n";

}  // namespace

int main() {
    std::printf("Scheme A softening - full frame sequence, %u frames\n\n", kFrames);
    Gpu gpu;
    if (!gpu.init()) { std::printf("no device\n"); return 2; }

    const DXGI_FORMAT srgb = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    const DXGI_FORMAT unorm = DXGI_FORMAT_B8G8R8A8_UNORM;

    ComPtr<ID3D12Resource> swap(texture(gpu.device.Get(), kSwapW, kSwapH, srgb,
                                        D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON));
    ComPtr<ID3D12Resource> twin(texture(gpu.device.Get(), kCrop, kCrop, unorm, D3D12_RESOURCE_FLAG_NONE,
                                        D3D12_RESOURCE_STATE_COMMON));
    ComPtr<ID3D12Resource> orig_tex(texture(gpu.device.Get(), kCrop, kCrop, unorm,
                                            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON));
    ComPtr<ID3D12Resource> blend_tex(texture(gpu.device.Get(), kCrop, kCrop, unorm,
                                             D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON));
    if (!swap || !twin || !orig_tex || !blend_tex) { std::printf("textures failed\n"); return 2; }

    // The eye is the original value everywhere; the twin holds the answer, as the network leaves it.
    if (!fill(gpu, swap.Get(), kSwapW, kSwapH, srgb, D3D12_RESOURCE_STATE_RENDER_TARGET, kOrig) ||
        !fill(gpu, twin.Get(), kCrop, kCrop, unorm, D3D12_RESOURCE_STATE_COMMON, kDlss)) {
        std::printf("initial fill failed\n"); return 2;
    }

    // Pipeline.
    D3D12_ROOT_PARAMETER params[2]{};
    D3D12_DESCRIPTOR_RANGE srv{};
    srv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; srv.NumDescriptors = 2;
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable.NumDescriptorRanges = 1; params[0].DescriptorTable.pDescriptorRanges = &srv;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants.ShaderRegister = 0; params[1].Constants.Num32BitValues = 4;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rs{}; rs.NumParameters = 2; rs.pParameters = params;
    rs.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ComPtr<ID3DBlob> sig, err;
    if (FAILED(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) return 2;
    ComPtr<ID3D12RootSignature> root;
    gpu.device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&root));
    ComPtr<ID3DBlob> vsb, psb;
    if (FAILED(D3DCompile(kVs, std::strlen(kVs), "vs", nullptr, nullptr, "vs_main", "vs_5_0", 0, 0, &vsb, &err))) return 2;
    err.Reset();
    if (FAILED(D3DCompile(kPs, std::strlen(kPs), "ps", nullptr, nullptr, "main", "ps_5_0", 0, 0, &psb, &err))) return 2;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root.Get();
    pd.VS = {vsb->GetBufferPointer(), vsb->GetBufferSize()};
    pd.PS = {psb->GetBufferPointer(), psb->GetBufferSize()};
    pd.InputLayout = {nullptr, 0};
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.RTVFormats[0] = unorm; pd.NumRenderTargets = 1; pd.SampleDesc.Count = 1; pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; pd.RasterizerState.DepthClipEnable = TRUE;
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.DepthStencilState.DepthEnable = FALSE; pd.DepthStencilState.StencilEnable = FALSE;
    ComPtr<ID3D12PipelineState> pso;
    if (FAILED(gpu.device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso)))) { std::printf("pso failed\n"); return 2; }

    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2,
                                  D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ComPtr<ID3D12DescriptorHeap> heap;
    gpu.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap));
    const UINT inc = gpu.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_DESCRIPTOR_HEAP_DESC rd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE};
    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    gpu.device->CreateDescriptorHeap(&rd, IID_PPV_ARGS(&rtv_heap));
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
    gpu.device->CreateRenderTargetView(blend_tex.Get(), nullptr, rtv);

    // The states the soften tracks, exactly as nr_pe_soften.cpp does.
    D3D12_RESOURCE_STATES orig_state = D3D12_RESOURCE_STATE_COMMON;
    D3D12_RESOURCE_STATES blend_state = D3D12_RESOURCE_STATE_COMMON;
    D3D12_RESOURCE_STATES swap_state = D3D12_RESOURCE_STATE_RENDER_TARGET;

    std::vector<int> row;
    for (std::uint32_t frame = 1; frame <= kFrames; ++frame) {
        // --- record_capture ---
        gpu.barrier(swap.Get(), swap_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        gpu.barrier(orig_tex.Get(), orig_state, D3D12_RESOURCE_STATE_COPY_DEST);
        {
            D3D12_TEXTURE_COPY_LOCATION d{}; d.pResource = orig_tex.Get();
            d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION s{}; s.pResource = swap.Get();
            s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_BOX box{}; box.left = kCropX; box.top = kCropY;
            box.right = kCropX + kCrop; box.bottom = kCropY + kCrop; box.back = 1;
            gpu.list->CopyTextureRegion(&d, 0, 0, 0, &s, &box);
        }
        gpu.barrier(orig_tex.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        orig_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        gpu.barrier(swap.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, swap_state);
        // (the network would run here; the twin already holds its answer)

        // --- record_blend ---
        gpu.barrier(twin.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sv.Texture2D.MipLevels = 1; sv.Format = unorm;
        D3D12_CPU_DESCRIPTOR_HANDLE c = heap->GetCPUDescriptorHandleForHeapStart();
        gpu.device->CreateShaderResourceView(orig_tex.Get(), &sv, c);
        c.ptr += inc;
        gpu.device->CreateShaderResourceView(twin.Get(), &sv, c);
        gpu.barrier(blend_tex.Get(), blend_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        gpu.list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        D3D12_VIEWPORT vp{}; vp.Width = float(kCrop); vp.Height = float(kCrop); vp.MaxDepth = 1.0f;
        gpu.list->RSSetViewports(1, &vp);
        D3D12_RECT sc{0, 0, LONG(kCrop), LONG(kCrop)};
        gpu.list->RSSetScissorRects(1, &sc);
        gpu.list->SetGraphicsRootSignature(root.Get());
        gpu.list->SetPipelineState(pso.Get());
        ID3D12DescriptorHeap* heaps[]{heap.Get()};
        gpu.list->SetDescriptorHeaps(1, heaps);
        gpu.list->SetGraphicsRootDescriptorTable(0, heap->GetGPUDescriptorHandleForHeapStart());
        const float cb[4]{float(kBand), float(kCrop), float(kCrop), 0.0f};
        gpu.list->SetGraphicsRoot32BitConstants(1, 4, cb, 0);
        gpu.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        gpu.list->DrawInstanced(3, 1, 0, 0);
        gpu.barrier(blend_tex.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        blend_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
        gpu.barrier(twin.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);

        // --- the copy back ---
        gpu.barrier(swap.Get(), swap_state, D3D12_RESOURCE_STATE_COPY_DEST);
        {
            D3D12_TEXTURE_COPY_LOCATION d{}; d.pResource = swap.Get();
            d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION s{}; s.pResource = blend_tex.Get();
            s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_BOX box{}; box.left = 0; box.top = 0; box.right = kCrop; box.bottom = kCrop; box.back = 1;
            gpu.list->CopyTextureRegion(&d, kCropX, kCropY, 0, &s, &box);
        }
        gpu.barrier(swap.Get(), D3D12_RESOURCE_STATE_COPY_DEST, swap_state);

        // --- read back one row ---
        D3D12_HEAP_PROPERTIES rh{}; rh.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rb{}; rb.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rb.Width = row_pitch(kSwapW) * kSwapH; rb.Height = 1; rb.DepthOrArraySize = 1; rb.MipLevels = 1;
        rb.SampleDesc.Count = 1; rb.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> down;
        gpu.device->CreateCommittedResource(&rh, D3D12_HEAP_FLAG_NONE, &rb,
                                            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&down));
        gpu.barrier(swap.Get(), swap_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION dt{}; dt.pResource = down.Get();
        dt.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dt.PlacedFootprint.Footprint.Format = srgb;
        dt.PlacedFootprint.Footprint.Width = kSwapW; dt.PlacedFootprint.Footprint.Height = kSwapH;
        dt.PlacedFootprint.Footprint.Depth = 1;
        dt.PlacedFootprint.Footprint.RowPitch = UINT(row_pitch(kSwapW));
        D3D12_TEXTURE_COPY_LOCATION st{}; st.pResource = swap.Get();
        st.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        gpu.list->CopyTextureRegion(&dt, 0, 0, 0, &st, nullptr);
        gpu.barrier(swap.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, swap_state);
        gpu.submit();
        void* m = nullptr;
        down->Map(0, nullptr, &m);
        const auto* q = static_cast<const std::uint8_t*>(m);
        row.clear();
        const std::uint64_t pitch = row_pitch(kSwapW);
        for (std::uint32_t x = 0; x < kCrop; ++x)
            row.push_back(q[std::size_t(kCropY) * pitch + (kCropX + x) * 4]);
        // sample the centre of the crop on its middle row, not the first row
        const int centre = q[std::size_t(kCropY + kCrop / 2) * pitch + (kCropX + kCrop / 2) * 4];
        const int outside = q[std::size_t(kCropY) * pitch + (kCropX - 1) * 4];
        down->Unmap(0, nullptr);

        char label[160];
        std::snprintf(label, sizeof label, "frame %u: crop's first pixel == original (%d)", frame, kOrig);
        check(row.front() == kOrig, label);
        std::snprintf(label, sizeof label, "frame %u: crop's centre pixel == answer (%d)", frame, kDlss);
        check(centre == kDlss, label);
        std::snprintf(label, sizeof label, "frame %u: no step at the border (%d -> %d)", frame,
                      outside, row.front());
        check(std::abs(outside - row.front()) <= 1, label);
    }

    std::printf("\n%s\n", failures == 0 ? "All checks passed." : "FAILURES");
    return failures == 0 ? 0 : 1;
}
