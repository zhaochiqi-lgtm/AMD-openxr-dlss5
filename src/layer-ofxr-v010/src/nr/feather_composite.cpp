// See feather_composite.hpp.

#include "feather_composite.hpp"

#include <windows.h>

#if defined(XRFG_HAVE_FEATHER_COMPOSITE)
#include "feather_composite_cso.h"
#endif

#include <algorithm>
#include <cstring>
#include <vector>

namespace xrfg::nr {
namespace {

constexpr std::uint32_t kMaxFramesInFlight = 4;

bool failed(HRESULT hr, const char* what, std::string* error) {
    if (SUCCEEDED(hr)) {
        return false;
    }
    char text[160]{};
    std::snprintf(text, sizeof text, "%s failed (hr=0x%08lX)", what, static_cast<unsigned long>(hr));
    if (error) {
        *error = text;
    }
    return true;
}

void transition(ID3D12GraphicsCommandList* cmd, ID3D12Resource* resource, std::uint32_t slice,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    if (before == after) {
        return;
    }
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = slice;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    cmd->ResourceBarrier(1, &barrier);
}

void copy_region(ID3D12GraphicsCommandList* cmd, ID3D12Resource* src, std::uint32_t src_slice,
                 std::uint32_t src_x, std::uint32_t src_y, ID3D12Resource* dst,
                 std::uint32_t dst_slice, std::uint32_t dst_x, std::uint32_t dst_y,
                 std::uint32_t width, std::uint32_t height) {
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = src;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    from.SubresourceIndex = src_slice;

    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = dst;
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    to.SubresourceIndex = dst_slice;

    D3D12_BOX box{};
    box.left = src_x;
    box.top = src_y;
    box.front = 0;
    box.right = src_x + width;
    box.bottom = src_y + height;
    box.back = 1;

    cmd->CopyTextureRegion(&to, dst_x, dst_y, 0, &from, &box);
}

}  // namespace

struct FeatherComposite::Impl {
    ID3D12Device* device{};
    std::uint32_t side{};        // the crop
    std::uint32_t eye_w{}, eye_h{};  // the eye, which the backups are made at
    std::uint32_t ready_side{};
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
    std::string error;

    ID3D12RootSignature* root{};
    ID3D12PipelineState* pso{};

    // The picture before the network and its answer, copied out of the eye so the draw can read
    // them while it writes the eye.
    //
    // ONE PAIR PER EYE. Both eyes of a double-wide swapchain are processed in the same frame, and a
    // single pair was overwritten by the second eye's backup before the first eye's composite had
    // run on the GPU - the first eye then read the other eye's picture, which is what flickering
    // looks like. Two slots are enough for any stereo pair; `si` below indexes them.
    static constexpr std::size_t kEyeSlots = 2;
    ID3D12Resource* before[kEyeSlots]{};
    ID3D12Resource* answer[kEyeSlots]{};
    ID3D12Resource* mask{};

    // Views are tied to one resource, and the eye comes from a different texture between frames,
    // so the RTV and SRV heap is rebuilt per draw.
    ID3D12DescriptorHeap* views{};

    struct Slot {
        ID3D12CommandAllocator* allocator{};
        ID3D12GraphicsCommandList* list{};
        std::uint64_t value{};
    };
    Slot slots[kMaxFramesInFlight];

    bool create_mask(std::uint32_t side, std::uint32_t feather_pixels) {
        // VaM's curve (dx11compositor.cpp ps_fs): 1 inside, 0.5 on the border, the gradient
        // entirely inside so its slope is that of a ramp straddling the border at half the width.
        const std::uint32_t band = feather_pixels < side / 2 ? feather_pixels : side / 2;
        const float feather = side != 0 ? float(band) / float(side) : 0.0f;
        const float ramp_start = 1.0f - 2.0f * feather;

        std::vector<float> values(std::size_t(side) * side * 4);
        for (std::uint32_t y = 0; y < side; ++y) {
            for (std::uint32_t x = 0; x < side; ++x) {
                const float nx = (float(x) + 0.5f) / float(side);
                const float ny = (float(y) + 0.5f) / float(side);
                const float d = std::max(std::abs(nx - 0.5f), std::abs(ny - 0.5f)) * 2.0f;

                float weight;
                if (band == 0 || d <= ramp_start) {
                    weight = 1.0f;
                } else if (d >= 1.0f) {
                    weight = 0.5f;
                } else {
                    const float t = (d - ramp_start) / (1.0f - ramp_start);
                    weight = 1.0f - 0.5f * (t * t * (3.0f - 2.0f * t));
                }
                float* p = &values[(std::size_t(y) * side + x) * 4];
                p[0] = weight;
                p[1] = weight;
                p[2] = weight;
                p[3] = 1.0f;
            }
        }

        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;

        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = side;
        desc.Height = side;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;

        if (failed(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                   D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                   IID_PPV_ARGS(&mask)),
                   "the feather mask", &error)) {
            return false;
        }

        const std::size_t tight_row = std::size_t(side) * 4 * sizeof(float);
        const std::size_t row_bytes = (tight_row + 255) & ~std::size_t(255);

        D3D12_RESOURCE_DESC up{};
        up.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        up.Width = row_bytes * side;
        up.Height = 1;
        up.DepthOrArraySize = 1;
        up.MipLevels = 1;
        up.SampleDesc.Count = 1;
        up.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        D3D12_HEAP_PROPERTIES upload_heap{};
        upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;

        ID3D12Resource* upload = nullptr;
        if (failed(device->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &up,
                                                   D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                   IID_PPV_ARGS(&upload)),
                   "the feather mask's upload buffer", &error)) {
            return false;
        }

        void* mapped{};
        if (SUCCEEDED(upload->Map(0, nullptr, &mapped))) {
            auto* dst = static_cast<std::uint8_t*>(mapped);
            for (std::uint32_t y = 0; y < side; ++y) {
                std::memcpy(dst + std::size_t(y) * row_bytes, &values[std::size_t(y) * side * 4],
                            tight_row);
            }
            upload->Unmap(0, nullptr);
        }

        // One upload at setup, on a queue of our own; waiting here costs nothing next to the
        // network build that follows.
        bool ok = false;
        ID3D12CommandAllocator* allocator = nullptr;
        ID3D12GraphicsCommandList* list = nullptr;
        ID3D12Fence* fence = nullptr;
        ID3D12CommandQueue* queue = nullptr;
        HANDLE event = nullptr;
        do {
            if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                      IID_PPV_ARGS(&allocator)))) break;
            if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator,
                                                 nullptr, IID_PPV_ARGS(&list)))) break;

            D3D12_TEXTURE_COPY_LOCATION to{};
            to.pResource = mask;
            to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            to.SubresourceIndex = 0;

            D3D12_TEXTURE_COPY_LOCATION from{};
            from.pResource = upload;
            from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            from.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            from.PlacedFootprint.Footprint.Width = side;
            from.PlacedFootprint.Footprint.Height = side;
            from.PlacedFootprint.Footprint.Depth = 1;
            from.PlacedFootprint.Footprint.RowPitch = UINT(row_bytes);
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);

            transition(list, mask, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                       D3D12_RESOURCE_STATE_COPY_DEST,
                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

            if (FAILED(list->Close())) break;
            if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) break;
            event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (event == nullptr) break;

            D3D12_COMMAND_QUEUE_DESC qd{};
            qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            if (FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) break;

            ID3D12CommandList* lists[]{list};
            queue->ExecuteCommandLists(1, lists);
            queue->Signal(fence, 1);
            if (fence->GetCompletedValue() < 1) {
                fence->SetEventOnCompletion(1, event);
                WaitForSingleObject(event, 5000);
            }
            ok = true;
        } while (false);

        if (event) CloseHandle(event);
        if (queue) queue->Release();
        if (fence) fence->Release();
        if (list) list->Release();
        if (allocator) allocator->Release();
        upload->Release();

        if (!ok) {
            error = "could not upload the feather mask";
            return false;
        }
        return true;
    }

    bool create_scratch(const char* what, ID3D12Resource** out, D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;

        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = eye_w;
        desc.Height = eye_h;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;

        // Created in the state the first frame's transition expects to come from, so the second
        // and every later frame's barrier is legal. Creating them COMMON meant only the first
        // frame's copy could run; every later one asked to go COMMON -> COPY_DEST from a texture
        // that was no longer COMMON, and the copy did nothing.
        return !failed(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state,
                                                       nullptr, IID_PPV_ARGS(out)),
                       what, &error);
    }

    bool create_pipeline() {
#if !defined(XRFG_HAVE_FEATHER_COMPOSITE)
        error = "the feather shaders were not compiled into this build";
        return false;
#else
        D3D12_ROOT_PARAMETER params[2]{};

        D3D12_DESCRIPTOR_RANGE srv{};
        srv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srv.NumDescriptors = 3;   // answer, before, mask
        srv.BaseShaderRegister = 0;
        srv.OffsetInDescriptorsFromTableStart = 0;

        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable.NumDescriptorRanges = 1;
        params[0].DescriptorTable.pDescriptorRanges = &srv;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants.ShaderRegister = 0;
        params[1].Constants.RegisterSpace = 0;
        params[1].Constants.Num32BitValues = 4;   // crop origin (2) + crop size (2)
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC rs{};
        rs.NumParameters = 2;
        rs.pParameters = params;
        rs.NumStaticSamplers = 0;
        rs.pStaticSamplers = nullptr;
        rs.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ID3DBlob* serialized = nullptr;
        ID3DBlob* rs_error = nullptr;
        const HRESULT hr = D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1,
                                                       &serialized, &rs_error);
        if (rs_error) rs_error->Release();
        if (failed(hr, "the feather root signature's serialization", &error)) {
            return false;
        }
        const HRESULT created = device->CreateRootSignature(0, serialized->GetBufferPointer(),
                                                            serialized->GetBufferSize(),
                                                            IID_PPV_ARGS(&root));
        serialized->Release();
        if (failed(created, "the feather root signature", &error)) {
            return false;
        }

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root;
        pd.VS.pShaderBytecode = detail::kFeatherVS;
        pd.VS.BytecodeLength = detail::kFeatherVSSize;
        pd.PS.pShaderBytecode = detail::kFeatherPS;
        pd.PS.BytecodeLength = detail::kFeatherPSSize;
        // No vertex buffer: the triangle comes from SV_VertexID.
        pd.InputLayout = {nullptr, 0};
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.RTVFormats[0] = format;
        pd.NumRenderTargets = 1;
        pd.SampleDesc.Count = 1;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        // The draw replaces what is there; no blending against it.
        pd.BlendState.RenderTarget[0].BlendEnable = FALSE;
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.DepthStencilState.DepthEnable = FALSE;
        pd.DepthStencilState.StencilEnable = FALSE;

        return !failed(device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso)),
                       "the feather pipeline", &error);
#endif
    }

    bool create_views() {
        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        // Three views per eye, not three in total. The heap is written on the CPU while the draw
        // that reads it may still be queued, so sharing one set between the two eyes meant the
        // right eye's views replaced the left eye's before its draw ran - the left eye then drew
        // the right eye's answer, which is what "the right eye's DLSS appears in the left eye"
        // was. Each eye gets its own block and nothing overwrites it.
        heap_desc.NumDescriptors = UINT(3 * Impl::kEyeSlots);
        heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        return !failed(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&views)),
                       "the feather descriptor heap", &error);
    }

    Slot* take_slot(std::uint64_t completed) {
        for (Slot& slot : slots) {
            if (slot.list != nullptr && slot.value != 0 && slot.value <= completed) {
                slot.list->Release();
                slot.list = nullptr;
                slot.allocator->Release();
                slot.allocator = nullptr;
                slot.value = 0;
            }
        }
        for (Slot& slot : slots) {
            if (slot.list == nullptr) {
                return &slot;
            }
        }
        return nullptr;
    }
};

FeatherComposite::FeatherComposite() : impl_(std::make_unique<Impl>()) {}

FeatherComposite::~FeatherComposite() { reset(); }

bool FeatherComposite::ensure(ID3D12Device* device, std::uint32_t side, std::uint32_t eye_width,
                              std::uint32_t eye_height, DXGI_FORMAT format,
                              std::uint32_t feather_pixels, std::string* error) {
    Impl& impl = *impl_;
    if (device == nullptr || side == 0 || format == DXGI_FORMAT_UNKNOWN) {
        impl.error = "the feather composite needs a device, a side and a format";
        if (error) *error = impl.error;
        return false;
    }
    const std::uint32_t want_w = eye_width != 0 ? eye_width : side;
    const std::uint32_t want_h = eye_height != 0 ? eye_height : side;
    // The eye's extent is part of the identity, not just the crop's: the application's render
    // scale is a setting, so the eye rectangle can change while the game runs. Reusing a composite
    // built for the old extent would copy and draw at the wrong size - and a mismatch on the eye
    // is a texture read or write running off the end, which removes the device.
    if (impl.ready_side == side && impl.pso != nullptr && impl.eye_w == want_w &&
        impl.eye_h == want_h && impl.format == format) {
        return true;
    }
    reset();

    impl.device = device;
    impl.side = side;
    impl.eye_w = want_w;
    impl.eye_h = want_h;
    impl.format = format;

    bool made = impl.create_pipeline() && impl.create_mask(side, feather_pixels);
    for (std::size_t i = 0; made && i < Impl::kEyeSlots; ++i) {
        made = impl.create_scratch("the feather's before texture", &impl.before[i],
                                      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE) &&
               impl.create_scratch("the feather's answer texture", &impl.answer[i],
                                      D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    if (!made || !impl.create_views()) {
        if (error) *error = impl.error;
        impl.error.clear();
        return false;
    }

    impl.ready_side = side;
    return true;
}

bool FeatherComposite::ready() const noexcept {
    return impl_ != nullptr && impl_->pso != nullptr && impl_->views != nullptr;
}

std::uint32_t FeatherComposite::side() const noexcept {
    return impl_ != nullptr ? impl_->side : 0;
}

bool FeatherComposite::record_backup(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target,
                                     std::uint32_t slice, std::uint32_t x, std::uint32_t y,
                                     std::uint32_t width, std::uint32_t height) {
    Impl& impl = *impl_;
    // Which eye this is: the left eye's rectangle starts at x = 0, the right eye's does not. The
    // scratch pair is per eye, so one eye's backup cannot overwrite the other's copy before its
    // composite has run on the GPU.
    const std::size_t si = x == 0 ? 0 : 1;
    if (!ready() || cmd == nullptr || target == nullptr || impl.before[si] == nullptr) {
        return false;
    }
    // The eye rectangle, not the crop: the peripheral gain reads this outside the crop too.
    if (width == 0 || height == 0) {
        return false;
    }

    transition(cmd, target, slice, D3D12_RESOURCE_STATE_RENDER_TARGET,
               D3D12_RESOURCE_STATE_COPY_SOURCE);
    // The previous frame left this texture as a shader resource; COMMON is only its creation
    // state, so transitioning from COMMON on the second frame is an invalid barrier and the copy
    // silently does nothing - which is what left the left eye's periphery black every frame.
    transition(cmd, impl.before[si], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    copy_region(cmd, target, slice, x, y, impl.before[si], 0, 0, 0, width, height);
    transition(cmd, impl.before[si], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
               D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(cmd, target, slice, D3D12_RESOURCE_STATE_COPY_SOURCE,
               D3D12_RESOURCE_STATE_RENDER_TARGET);
    return true;
}
bool FeatherComposite::record_composite(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target,
                                       std::uint32_t slice, std::uint32_t x, std::uint32_t y,
                                       std::uint32_t width, std::uint32_t height,
                                       std::uint32_t crop_x, std::uint32_t crop_y,
                                       std::uint32_t crop_w, std::uint32_t crop_h,
                                       float outer_gain) {
    Impl& impl = *impl_;
    const std::size_t si = x == 0 ? 0 : 1;
    if (!ready() || cmd == nullptr || target == nullptr || impl.before[si] == nullptr ||
        impl.answer[si] == nullptr) {
        char text[220]{};
        std::snprintf(text, sizeof text,
                      "composite refused: ready=%d cmd=%p target=%p before=%p answer=%p",
                      ready() ? 1 : 0, static_cast<void*>(cmd), static_cast<void*>(target),
                      static_cast<void*>(impl.before[si]), static_cast<void*>(impl.answer[si]));
        impl.error = text;
        return false;
    }
    if (width == 0 || height == 0 || crop_w == 0 || crop_h == 0) {
        char text[220]{};
        std::snprintf(text, sizeof text, "composite refused: eye %ux%u crop %ux%u", width, height,
                      crop_w, crop_h);
        impl.error = text;
        return false;
    }

    // The answer is copied out of the eye first: the draw writes the eye, and a resource cannot
    // be a shader read and a render target at once. Only the crop carries an answer; the rest of
    // the eye is the application's picture and comes from the backup.
    //
    // `answer` is the EYE's size, so both its coordinates are eye-relative: the crop's place in
    // the eye is (crop_x - x, crop_y - y). Using the absolute crop_x/crop_y here instead put the
    // right eye's crop past the end of the texture (2922 + 1600 > 2700) and left the left eye's
    // answer mostly uninitialised, which is what a black periphery looked like.
    transition(cmd, target, slice, D3D12_RESOURCE_STATE_RENDER_TARGET,
               D3D12_RESOURCE_STATE_COPY_SOURCE);
    // Same as efore: the previous frame left it a pixel-shader resource.
    transition(cmd, impl.answer[si], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    copy_region(cmd, target, slice, crop_x, crop_y, impl.answer[si], 0, crop_x - x, crop_y - y,
                crop_w, crop_h);
    transition(cmd, impl.answer[si], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
               D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    transition(cmd, target, slice, D3D12_RESOURCE_STATE_COPY_SOURCE,
               D3D12_RESOURCE_STATE_RENDER_TARGET);

    // The RTV is tied to this frame's texture, so it is made here; the SRVs are the same every
    // frame but share the heap. The draw covers the whole eye now, which is what lets the
    // periphery be lifted: it reads `before` there, never the answer.
    // This eye's block of three views. The heap is written every frame while the previous frame's
    // draw may still be queued, so the block must belong to the eye and to nothing else.
    const UINT inc = impl.device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE base = impl.views->GetCPUDescriptorHandleForHeapStart();
    base.ptr += SIZE_T(si) * 3 * inc;

    D3D12_SHADER_RESOURCE_VIEW_DESC srvd{};
    srvd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvd.Texture2D.MipLevels = 1;

    srvd.Format = impl.format;
    impl.device->CreateShaderResourceView(impl.answer[si], &srvd, base);
    D3D12_CPU_DESCRIPTOR_HANDLE second = base;
    second.ptr += inc;
    impl.device->CreateShaderResourceView(impl.before[si], &srvd, second);
    D3D12_CPU_DESCRIPTOR_HANDLE third = base;
    third.ptr += inc * 2;
    srvd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    impl.device->CreateShaderResourceView(impl.mask, &srvd, third);

    D3D12_RENDER_TARGET_VIEW_DESC rtvd{};
    rtvd.Format = impl.format;
    rtvd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
    rtvd.Texture2DArray.FirstArraySlice = slice;
    rtvd.Texture2DArray.ArraySize = 1;
    rtvd.Texture2DArray.MipSlice = 0;
    ID3D12DescriptorHeap* rtv_heap = nullptr;
    D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{};
    rtv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtv_desc.NumDescriptors = 1;
    if (FAILED(impl.device->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&rtv_heap)))) {
        return false;
    }
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv_handle = rtv_heap->GetCPUDescriptorHandleForHeapStart();
    impl.device->CreateRenderTargetView(target, &rtvd, rtv_handle);

    cmd->OMSetRenderTargets(1, &rtv_handle, FALSE, nullptr);

    D3D12_VIEWPORT viewport{};
    viewport.TopLeftX = float(x);
    viewport.TopLeftY = float(y);
    viewport.Width = float(width);
    viewport.Height = float(height);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    cmd->RSSetViewports(1, &viewport);

    D3D12_RECT scissor{};
    scissor.left = LONG(x);
    scissor.top = LONG(y);
    scissor.right = LONG(x + width);
    scissor.bottom = LONG(y + height);
    cmd->RSSetScissorRects(1, &scissor);

    cmd->SetGraphicsRootSignature(impl.root);
    cmd->SetPipelineState(impl.pso);
    ID3D12DescriptorHeap* heaps[]{impl.views};
    cmd->SetDescriptorHeaps(1, heaps);
    D3D12_GPU_DESCRIPTOR_HANDLE table = impl.views->GetGPUDescriptorHandleForHeapStart();
    table.ptr += UINT64(si) * 3 * inc;
    cmd->SetGraphicsRootDescriptorTable(0, table);

    // cropOrigin (2) + cropSize (2) + eyeOrigin (2) + outerGain (2).
    const float push[8]{float(crop_x - x), float(crop_y - y), float(crop_w), float(crop_h),
                        float(x), float(y), outer_gain, outer_gain};
    cmd->SetGraphicsRoot32BitConstants(1, 8, push, 0);

    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->DrawInstanced(3, 1, 0, 0);

    rtv_heap->Release();
    return true;
}

const std::string& FeatherComposite::last_error() const noexcept {
    static const std::string empty;
    return impl_ != nullptr ? impl_->error : empty;
}

void FeatherComposite::reset() {
    if (impl_ == nullptr) {
        return;
    }
    Impl& impl = *impl_;
    for (Impl::Slot& slot : impl.slots) {
        if (slot.list) { slot.list->Release(); slot.list = nullptr; }
        if (slot.allocator) { slot.allocator->Release(); slot.allocator = nullptr; }
        slot.value = 0;
    }
    if (impl.views) { impl.views->Release(); impl.views = nullptr; }
    if (impl.pso) { impl.pso->Release(); impl.pso = nullptr; }
    if (impl.root) { impl.root->Release(); impl.root = nullptr; }
    for (std::size_t i = 0; i < Impl::kEyeSlots; ++i) {
        if (impl.before[i]) { impl.before[i]->Release(); impl.before[i] = nullptr; }
        if (impl.answer[i]) { impl.answer[i]->Release(); impl.answer[i] = nullptr; }
    }
    if (impl.mask) { impl.mask->Release(); impl.mask = nullptr; }
    impl.side = 0;
    impl.ready_side = 0;
    impl.format = DXGI_FORMAT_UNKNOWN;
    impl.device = nullptr;
    impl.error.clear();
}

}  // namespace xrfg::nr
