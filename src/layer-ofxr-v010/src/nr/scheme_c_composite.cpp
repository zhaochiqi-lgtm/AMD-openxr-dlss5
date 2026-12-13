// See scheme_c_composite.hpp.

#include "scheme_c_composite.hpp"

#include <windows.h>

#if defined(XRFG_HAVE_SCHEME_C)
#include "scheme_c_composite_cso.h"
#endif

#include <cstdio>

namespace xrfg::nr {
namespace {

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

void copy_rect(ID3D12GraphicsCommandList* cmd, ID3D12Resource* src, std::uint32_t src_slice,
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

// The eight numbers the scale shader takes, in the order the cbuffer declares them.
struct PushScale {
    float src_origin[2];
    float src_size[2];
    float src_tex_size[2];
    float dst_size[2];
};

}  // namespace

struct SchemeCComposite::Impl {
    ID3D12Device* device{};
    std::uint32_t eye_w{}, eye_h{}, net{};
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
    std::string error;

    ID3D12RootSignature* root{};
    ID3D12PipelineState* pso_scale{};

    ID3D12Resource* sharp_in{};
    ID3D12Resource* reduced_in{};

    ID3D12DescriptorHeap* srv_heap{};   // one entry, rewritten per draw
    ID3D12DescriptorHeap* rtv_heap{};   // one entry, rewritten per draw

    D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu{};
    D3D12_CPU_DESCRIPTOR_HANDLE rtv_cpu{};

    bool ok{};

    ID3D12Resource* make_texture(std::uint32_t w, std::uint32_t h, const char* what) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = w;
        desc.Height = h;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        // ALLOW_RENDER_TARGET: these are RTVs as well as SRVs, and a FLAG_NONE texture may not be
        // transitioned into RENDER_TARGET at all on this driver.
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        ID3D12Resource* out = nullptr;
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                   D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                   IID_PPV_ARGS(&out)))) {
            char text[160]{};
            std::snprintf(text, sizeof text, "%s (%ux%u) could not be created", what, w, h);
            error = text;
            return nullptr;
        }
        return out;
    }

    bool create_root() {
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.ShaderRegister = 0;
        params[0].Constants.Num32BitValues = 8;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 1;
        range.BaseShaderRegister = 0;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable.NumDescriptorRanges = 1;
        params[1].DescriptorTable.pDescriptorRanges = &range;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        sampler.ShaderRegister = 0;
        sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC desc{};
        desc.NumParameters = 2;
        desc.pParameters = params;
        desc.NumStaticSamplers = 1;
        desc.pStaticSamplers = &sampler;
        desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ID3DBlob* blob = nullptr;
        ID3DBlob* errors = nullptr;
        HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
        if (FAILED(hr)) {
            error = "D3D12SerializeRootSignature failed";
            if (errors) {
                error += ": ";
                error.append(static_cast<const char*>(errors->GetBufferPointer()),
                             errors->GetBufferSize());
            }
            if (blob) blob->Release();
            if (errors) errors->Release();
            return false;
        }
        hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                         IID_PPV_ARGS(&root));
        blob->Release();
        if (errors) errors->Release();
        return !failed(hr, "the scheme C root signature", &error);
    }

    bool create_pipeline() {
#ifndef XRFG_HAVE_SCHEME_C
        error = "the scheme C shaders were not compiled in";
        return false;
#else
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root;
        d.VS = {detail::kSchemeCVS, detail::kSchemeCVSSize};
        d.PS = {detail::kSchemeCScalePS, detail::kSchemeCScalePSSize};
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        d.SampleMask = UINT_MAX;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = format;
        d.SampleDesc.Count = 1;
        return !failed(device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso_scale)),
                       "the scheme C scale pipeline", &error);
#endif
    }

    bool create_heaps() {
        D3D12_DESCRIPTOR_HEAP_DESC srv{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1,
                                       D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
        if (failed(device->CreateDescriptorHeap(&srv, IID_PPV_ARGS(&srv_heap)),
                   "the scheme C SRV heap", &error)) {
            return false;
        }
        D3D12_DESCRIPTOR_HEAP_DESC rtv{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1,
                                       D3D12_DESCRIPTOR_HEAP_FLAG_NONE};
        if (failed(device->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&rtv_heap)),
                   "the scheme C RTV heap", &error)) {
            return false;
        }
        srv_cpu = srv_heap->GetCPUDescriptorHandleForHeapStart();
        srv_gpu = srv_heap->GetGPUDescriptorHandleForHeapStart();
        rtv_cpu = rtv_heap->GetCPUDescriptorHandleForHeapStart();
        return true;
    }

    void view_srv(ID3D12Resource* texture) {
        D3D12_SHADER_RESOURCE_VIEW_DESC s{};
        s.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        s.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        s.Format = format;
        s.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(texture, &s, srv_cpu);
    }
};

SchemeCComposite::SchemeCComposite() : impl_(std::make_unique<Impl>()) {}
SchemeCComposite::~SchemeCComposite() { reset(); }

bool SchemeCComposite::ensure(ID3D12Device* device, std::uint32_t eye_w, std::uint32_t eye_h,
                              std::uint32_t net, DXGI_FORMAT format, std::string* error) {
    if (impl_ == nullptr || device == nullptr || net == 0) {
        return false;
    }
    Impl& impl = *impl_;
    if (impl.ok && impl.eye_w == eye_w && impl.eye_h == eye_h && impl.net == net &&
        impl.format == format) {
        return true;
    }
    reset();
    impl.device = device;
    impl.eye_w = eye_w;
    impl.eye_h = eye_h;
    impl.net = net;
    impl.format = format;

    impl.sharp_in = impl.make_texture(net, net, "the sharp crop");
    impl.reduced_in = impl.make_texture(net, net, "the shrunk eye");
    if (!impl.sharp_in || !impl.reduced_in || !impl.create_root() || !impl.create_pipeline() ||
        !impl.create_heaps()) {
        if (error) {
            *error = impl.error;
        }
        reset();
        return false;
    }
    impl.ok = true;
    return true;
}

bool SchemeCComposite::ready() const noexcept { return impl_ != nullptr && impl_->ok; }

std::uint32_t SchemeCComposite::net_side() const noexcept {
    return impl_ != nullptr ? impl_->net : 0;
}

ID3D12Resource* SchemeCComposite::sharp_input() const noexcept {
    return impl_ != nullptr ? impl_->sharp_in : nullptr;
}

ID3D12Resource* SchemeCComposite::reduced_input() const noexcept {
    return impl_ != nullptr ? impl_->reduced_in : nullptr;
}

bool SchemeCComposite::record_crop(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target,
                                   std::uint32_t slice, std::uint32_t eye_x, std::uint32_t eye_y,
                                   std::uint32_t sharp_x, std::uint32_t sharp_y) {
    if (impl_ == nullptr || !impl_->ok || cmd == nullptr || target == nullptr) {
        return false;
    }
    Impl& impl = *impl_;
    // The crop's position inside the eye. The crop is the network's extent, which EyeProcessor
    // built from this eye and clamped to its smaller side, so the square fits by construction -
    // `sharp_x`/`sharp_y` are the centring offset inside the eye rectangle.
    // The target arrives in RENDER_TARGET (the network's contract) and is read here.
    transition(cmd, impl.sharp_in, D3D12_RESOURCE_STATE_COPY_DEST,
               D3D12_RESOURCE_STATE_COPY_DEST);
    transition(cmd, target, D3D12_RESOURCE_STATE_RENDER_TARGET,
               D3D12_RESOURCE_STATE_COPY_SOURCE);
    copy_rect(cmd, target, slice, eye_x + sharp_x, eye_y + sharp_y, impl.sharp_in, 0, 0, 0,
              impl.net, impl.net);
    transition(cmd, target, D3D12_RESOURCE_STATE_COPY_SOURCE,
               D3D12_RESOURCE_STATE_RENDER_TARGET);
    // The network reads the crop as COPY_SOURCE - that is the state `evaluate` hands the DLL (see
    // Runtime::evaluate's last argument), and it twins the resource itself, so leaving the crop in
    // anything else makes the hand-over decline.
    transition(cmd, impl.sharp_in, D3D12_RESOURCE_STATE_COPY_DEST,
               D3D12_RESOURCE_STATE_COPY_SOURCE);
    return true;
}

bool SchemeCComposite::record_shrink(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target,
                                     std::uint32_t slice, std::uint32_t eye_x, std::uint32_t eye_y,
                                     std::uint32_t eye_w, std::uint32_t eye_h) {
    if (impl_ == nullptr || !impl_->ok || cmd == nullptr || target == nullptr) {
        return false;
    }
    Impl& impl = *impl_;

    transition(cmd, target, D3D12_RESOURCE_STATE_RENDER_TARGET,
               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    impl.view_srv(target);

    ID3D12DescriptorHeap* heaps[]{impl.srv_heap};
    cmd->SetDescriptorHeaps(1, heaps);

    cmd->SetGraphicsRootSignature(impl.root);
    cmd->SetPipelineState(impl.pso_scale);
    PushScale p{};
    p.src_origin[0] = float(eye_x);
    p.src_origin[1] = float(eye_y);
    p.src_size[0] = float(eye_w);
    p.src_size[1] = float(eye_h);
    p.src_tex_size[0] = float(impl.eye_w);
    p.src_tex_size[1] = float(impl.eye_h);
    p.dst_size[0] = float(impl.net);
    p.dst_size[1] = float(impl.net);
    cmd->SetGraphicsRoot32BitConstants(0, 8, &p, 0);
    cmd->SetGraphicsRootDescriptorTable(1, impl.srv_gpu);

    D3D12_VIEWPORT vp{};
    vp.Width = float(impl.net);
    vp.Height = float(impl.net);
    vp.MaxDepth = 1.0f;
    cmd->RSSetViewports(1, &vp);
    D3D12_RECT sc{0, 0, LONG(impl.net), LONG(impl.net)};
    cmd->RSSetScissorRects(1, &sc);
    impl.device->CreateRenderTargetView(impl.reduced_in, nullptr, impl.rtv_cpu);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = impl.rtv_cpu;
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->DrawInstanced(3, 1, 0, 0);

    transition(cmd, target, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
               D3D12_RESOURCE_STATE_RENDER_TARGET);
    // The network reads the shrink as COPY_SOURCE, the same state `evaluate` hands the DLL.
    transition(cmd, impl.reduced_in, D3D12_RESOURCE_STATE_RENDER_TARGET,
               D3D12_RESOURCE_STATE_COPY_SOURCE);
    return true;
}

bool SchemeCComposite::record_compose(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target,
                                      std::uint32_t slice, std::uint32_t eye_x,
                                      std::uint32_t eye_y, std::uint32_t eye_w,
                                      std::uint32_t eye_h, std::uint32_t sharp_x,
                                      std::uint32_t sharp_y) {
    if (impl_ == nullptr || !impl_->ok || cmd == nullptr || target == nullptr) {
        return false;
    }
    Impl& impl = *impl_;

    // Step 5: the network left the reduced answer in COPY_SOURCE (`evaluate` hands the DLL that
    // state and twins the resource under it). It becomes a pixel-shader read.
    transition(cmd, impl.reduced_in, D3D12_RESOURCE_STATE_COPY_SOURCE,
               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    impl.view_srv(impl.reduced_in);

    ID3D12DescriptorHeap* heaps[]{impl.srv_heap};
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRootSignature(impl.root);
    cmd->SetPipelineState(impl.pso_scale);

    PushScale p{};
    p.src_origin[0] = 0.0f;
    p.src_origin[1] = 0.0f;
    p.src_size[0] = float(impl.net);
    p.src_size[1] = float(impl.net);
    p.src_tex_size[0] = float(impl.net);
    p.src_tex_size[1] = float(impl.net);
    p.dst_size[0] = float(eye_w);
    p.dst_size[1] = float(eye_h);
    cmd->SetGraphicsRoot32BitConstants(0, 8, &p, 0);
    cmd->SetGraphicsRootDescriptorTable(1, impl.srv_gpu);

    D3D12_VIEWPORT vp{};
    vp.TopLeftX = float(eye_x);
    vp.TopLeftY = float(eye_y);
    vp.Width = float(eye_w);
    vp.Height = float(eye_h);
    vp.MaxDepth = 1.0f;
    cmd->RSSetViewports(1, &vp);
    D3D12_RECT sc{LONG(eye_x), LONG(eye_y), LONG(eye_x + eye_w), LONG(eye_y + eye_h)};
    cmd->RSSetScissorRects(1, &sc);

    impl.device->CreateRenderTargetView(target, nullptr, impl.rtv_cpu);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = impl.rtv_cpu;
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->DrawInstanced(3, 1, 0, 0);

    // Step 6: the sharp answer straight over the centre. A copy, not a draw: no sampling, no
    // blending, exactly "put it over". The network left it in COPY_SOURCE, which is the state a
    // copy reads from anyway.
    transition(cmd, target, D3D12_RESOURCE_STATE_RENDER_TARGET,
               D3D12_RESOURCE_STATE_COPY_DEST);
    copy_rect(cmd, impl.sharp_in, 0, 0, 0, target, slice, eye_x + sharp_x, eye_y + sharp_y,
              impl.net, impl.net);
    transition(cmd, target, D3D12_RESOURCE_STATE_COPY_DEST,
               D3D12_RESOURCE_STATE_RENDER_TARGET);
    return true;
}

const std::string& SchemeCComposite::last_error() const noexcept {
    static const std::string empty;
    return impl_ != nullptr ? impl_->error : empty;
}

void SchemeCComposite::reset() {
    if (impl_ == nullptr) {
        return;
    }
    Impl& impl = *impl_;
    if (impl.pso_scale) impl.pso_scale->Release();
    if (impl.root) impl.root->Release();
    if (impl.sharp_in) impl.sharp_in->Release();
    if (impl.reduced_in) impl.reduced_in->Release();
    if (impl.srv_heap) impl.srv_heap->Release();
    if (impl.rtv_heap) impl.rtv_heap->Release();
    impl = Impl{};
    impl.error.clear();
}

}  // namespace xrfg::nr
