// The implementation behind nr_runtime.hpp. See that file for why this exists.
//
// Layout note: Runtime::Impl is a nested class, so it must be defined as `struct Runtime::Impl`
// rather than as a free `struct Impl` in an anonymous namespace - the two are different types and
// the compiler will say "Impl is an incomplete type" at every use. The helpers below are free
// functions and live in the usual anonymous namespace.

#include "nr_runtime.hpp"

#include <windows.h>

#include <string>
#include <atomic>
#include <vector>
#include <algorithm>
#include <cstring>

namespace xrfg::nr {
namespace {

// A trace of our own, beside the layer DLL. nr.log covers the frame loop; this says what the
// runtime did with each frame it was handed, which is the only place a decline is visible: the
// layer turns a decline into "keep the original picture" and nothing else would say so.
inline void nr_trace(const char* format, ...) {
    static FILE* file = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        wchar_t path[MAX_PATH]{};
        HMODULE self{};
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&nr_trace), &self);
        GetModuleFileNameW(self, path, MAX_PATH);
        std::wstring p{path};
        const auto slash = p.find_last_of(L'\\');
        if (slash != std::wstring::npos) {
            p.resize(slash + 1);
        }
        p += L"nr_runtime.log";
        file = _wfsopen(p.c_str(), L"a", _SH_DENYWR);
    }
    if (file == nullptr) {
        return;
    }
    char text[1024]{};
    va_list args;
    va_start(args, format);
    vsnprintf_s(text, sizeof text, _TRUNCATE, format, args);
    va_end(args);
    fprintf(file, "%s\n", text);
    fflush(file);
}

// The forwarder's exports. Signatures are the ones in nvngx.dll_dlssnr.dll's own header
// (nr_dlssnr_forwarder.cpp); keep them in step if that ABI ever moves.
using PFN_create = void* (*)(const wchar_t*, const wchar_t*, ID3D12Device*,
                             ID3D12GraphicsCommandList*, void*, unsigned int, unsigned int, int,
                             float, int, float, float, float, int, int);

using PFN_evaluate_v2 = int (*)(ID3D12GraphicsCommandList*, void*, void*, ID3D12Resource*,
                                ID3D12Resource*, ID3D12Resource*, ID3D12Resource*, unsigned int,
                                unsigned int, unsigned int, unsigned int, unsigned int, unsigned int,
                                unsigned int, unsigned int, unsigned int, unsigned int, int, int,
                                float, int, float, float, float, int, float, float);

// The queue-level entry (dlssnr_call_evaluate_queue): device, queue and the texture, no list.
using PFN_evaluate_queue = int (*)(ID3D12Device*, ID3D12CommandQueue*, void*, void*, ID3D12Resource*,
                                     ID3D12Resource*, unsigned int, unsigned int, int, float, int, float,
                                     float, float, int, float, float, int, int, int, int,
                                     ID3D12Resource*, int);
using PFN_release = void (*)(void*);
using PFN_set_extras = void (*)(void*, float, ID3D12Resource*, ID3D12Resource*, ID3D12Resource*,
                                unsigned int, unsigned int, unsigned int, unsigned int);
// The peripheral compression entry (dlssnr_call_set_spatial): a few numbers, no structs.
using PFN_set_spatial = void (*)(int, float, float, float, float);

void transition(ID3D12GraphicsCommandList* cmd, ID3D12Resource* resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after, std::uint32_t slice) {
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

// A staging texture holding one eye, sized to the region. Created once and reused: the region's
// size only changes on a swapchain recreate, which tears the whole Runtime down anyway.
struct Staging {
    ID3D12Resource* colour{};
    ID3D12Resource* output{};
    std::uint32_t width{};
    std::uint32_t height{};
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};

    bool matches(std::uint32_t w, std::uint32_t h, DXGI_FORMAT f) const noexcept {
        return colour != nullptr && width == w && height == h && format == f;
    }
};

struct Runtime::Impl {
    HMODULE module{};
    PFN_create create{};
    PFN_evaluate_v2 evaluate{};
    PFN_evaluate_queue evaluate_queue{};
    PFN_release release{};
    PFN_set_extras set_extras{};
    PFN_set_spatial set_spatial{};

    void* feature{};
    ID3D12Device* device{};
    std::uint32_t width{};
    std::uint32_t height{};
    Settings settings{};

    Staging staging;
    bool reset_pending{true};
    bool failed{false};
    std::string error;
    std::uint64_t dll_calls{};
    int last_dll_result{};

    // The feather mask: a linear RGBA32F texture the size of the network's square, R falling from 1
    // in the middle to 0 at the edges. Built once per feature extent and handed to the DLL with
    // every frame; the DLL blends the network's answer over the frame under it, which is what turns
    // the square's border into a gradient instead of a step.
    std::uint32_t feather_pixels{};
    ID3D12Resource* feather_mask{};
    std::uint32_t feather_side{};
    ID3D12Resource* feather_upload{};

    bool create_feather_mask(ID3D12Device* dev, std::uint32_t side) {
        destroy_feather_mask();
        if (side == 0 || feather_pixels == 0) {
            return true;   // no mask: a hard edge, which is what every earlier build had
        }

        const std::uint32_t band = feather_pixels < side / 2 ? feather_pixels : side / 2;
        if (band == 0) {
            return true;
        }

        // The gradient, as float RGBA. R is the weight; G/B/A are unused by the network but the
        // texture has to be RGBA32F, so they are filled with the same value.
        //
        // The ramp is VaM's (dx11compositor.cpp ps_fs, the foveation composite), and the shape
        // matters: it lives entirely INSIDE the square, over twice `feather_pixels`, so its slope
        // is that of a ramp straddling the boundary at half the width. At the boundary itself the
        // weight is 0.5 - the game's picture and the network's answer are equally visible there -
        // which is what spreads the brightness step over twice the distance a one-sided ramp
        // needs, instead of reading as a line.
        //
        // d is the square distance: 0 at the centre, exactly 1 on the crop's border. The weight
        // must reach 0 by d = 1 and never beyond it; past the border the answer texture ends and a
        // clamp sampler would smear its outermost column across the ramp.
        const std::size_t pixels = std::size_t(side) * side;
        std::vector<float> values(pixels * 4);
        const float feather = float(band) / float(side);   // normalised: 64 of 1600 -> 0.04
        const float ramp_start = 1.0f - 2.0f * feather;
        for (std::uint32_t y = 0; y < side; ++y) {
            for (std::uint32_t x = 0; x < side; ++x) {
                // 0..1 across the square, then -1..+1 from its centre.
                const float nx = (float(x) + 0.5f) / float(side);
                const float ny = (float(y) + 0.5f) / float(side);
                const float d = std::max(std::abs(nx - 0.5f), std::abs(ny - 0.5f)) * 2.0f;

                float weight;
                if (d <= ramp_start) {
                    weight = 1.0f;
                } else if (d >= 1.0f) {
                    weight = 0.0f;
                } else {
                    const float t = (d - ramp_start) / (1.0f - ramp_start);
                    weight = 1.0f - (t * t * (3.0f - 2.0f * t));   // 1 -> 0.5 at d = 1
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

        if (FAILED(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                IID_PPV_ARGS(&feather_mask)))) {
            error = "could not create the feather mask";
            return false;
        }

        // Upload buffer, row pitch padded to D3D12's 256-byte alignment.
        const std::size_t tight_row = std::size_t(side) * 4 * sizeof(float);
        const std::size_t row_bytes = (tight_row + 255) & ~std::size_t(255);
        const std::size_t upload_size = row_bytes * side;

        D3D12_RESOURCE_DESC up{};
        up.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        up.Width = upload_size;
        up.Height = 1;
        up.DepthOrArraySize = 1;
        up.MipLevels = 1;
        up.SampleDesc.Count = 1;
        up.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        D3D12_HEAP_PROPERTIES up_heap{};
        up_heap.Type = D3D12_HEAP_TYPE_UPLOAD;

        if (FAILED(dev->CreateCommittedResource(&up_heap, D3D12_HEAP_FLAG_NONE, &up,
                                                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                IID_PPV_ARGS(&feather_upload)))) {
            error = "could not create the feather mask's upload buffer";
            return false;
        }

        void* mapped{};
        if (FAILED(feather_upload->Map(0, nullptr, &mapped))) {
            error = "could not map the feather mask's upload buffer";
            return false;
        }
        auto* dst = static_cast<std::uint8_t*>(mapped);
        for (std::uint32_t y = 0; y < side; ++y) {
            std::memcpy(dst + std::size_t(y) * row_bytes, &values[std::size_t(y) * side * 4],
                        tight_row);
        }
        feather_upload->Unmap(0, nullptr);

        // Record the upload and drain it here: this runs once, at feature creation, where a wait is
        // free compared with the network build that follows.
        ID3D12CommandAllocator* allocator = nullptr;
        ID3D12GraphicsCommandList* list = nullptr;
        ID3D12Fence* fence = nullptr;
        HANDLE ready = nullptr;
        bool ok = false;
        do {
            if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                   IID_PPV_ARGS(&allocator)))) break;
            if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr,
                                              IID_PPV_ARGS(&list)))) break;

            D3D12_TEXTURE_COPY_LOCATION to{};
            to.pResource = feather_mask;
            to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            to.SubresourceIndex = 0;

            D3D12_TEXTURE_COPY_LOCATION from{};
            from.pResource = feather_upload;
            from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            from.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            from.PlacedFootprint.Footprint.Width = side;
            from.PlacedFootprint.Footprint.Height = side;
            from.PlacedFootprint.Footprint.Depth = 1;
            from.PlacedFootprint.Footprint.RowPitch = UINT(row_bytes);

            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);

            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = feather_mask;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            list->ResourceBarrier(1, &barrier);

            if (FAILED(list->Close())) break;
            if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) break;
            ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (ready == nullptr) break;

            // Submitted on a queue of its own: the caller's queue may not be idle yet.
            D3D12_COMMAND_QUEUE_DESC qd{};
            qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            ID3D12CommandQueue* queue = nullptr;
            if (FAILED(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) break;
            ID3D12CommandList* lists[]{list};
            queue->ExecuteCommandLists(1, lists);
            queue->Signal(fence, 1);
            if (fence->GetCompletedValue() < 1) {
                fence->SetEventOnCompletion(1, ready);
                WaitForSingleObject(ready, 5000);
            }
            queue->Release();
            ok = true;
        } while (false);

        if (ready) CloseHandle(ready);
        if (fence) fence->Release();
        if (list) list->Release();
        if (allocator) allocator->Release();

        if (!ok) {
            error = "could not upload the feather mask";
            destroy_feather_mask();
            return false;
        }

        feather_side = side;
        return true;
    }

    void destroy_feather_mask() {
        if (feather_mask) { feather_mask->Release(); feather_mask = nullptr; }
        if (feather_upload) { feather_upload->Release(); feather_upload = nullptr; }
        feather_side = 0;
    }

    bool create_staging(ID3D12Device* dev, std::uint32_t w, std::uint32_t h, DXGI_FORMAT format) {
        destroy_staging();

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
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;

        if (FAILED(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                IID_PPV_ARGS(&staging.colour)))) {
            error = "could not create the colour staging texture";
            return false;
        }
        if (FAILED(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                IID_PPV_ARGS(&staging.output)))) {
            error = "could not create the output staging texture";
            return false;
        }

        staging.width = w;
        staging.height = h;
        staging.format = format;
        return true;
    }

    void destroy_staging() {
        if (staging.colour) {
            staging.colour->Release();
            staging.colour = nullptr;
        }
        if (staging.output) {
            staging.output->Release();
            staging.output = nullptr;
        }
        staging.width = 0;
        staging.height = 0;
        staging.format = DXGI_FORMAT_UNKNOWN;
    }

    void unload() {
        if (feature != nullptr && release != nullptr) {
            release(feature);
            feature = nullptr;
        }
        destroy_staging();
        if (module != nullptr) {
            FreeLibrary(module);
            module = nullptr;
        }
        create = nullptr;
        evaluate = nullptr;
        evaluate_queue = nullptr;
        release = nullptr;
        set_extras = nullptr;
    }

    bool load_module(const std::wstring& module_dir) {
        const std::wstring path = module_dir + L"\\nvngx.dll_dlssnr.dll";

        module = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (module == nullptr) {
            error = "nvngx.dll_dlssnr.dll could not be loaded from " + std::to_string(GetLastError());
            return false;
        }

        create = reinterpret_cast<PFN_create>(GetProcAddress(module, "dlssnr_call_create"));
        evaluate =
            reinterpret_cast<PFN_evaluate_v2>(GetProcAddress(module, "dlssnr_call_evaluate_v2"));
        release = reinterpret_cast<PFN_release>(GetProcAddress(module, "dlssnr_call_release"));
        set_extras =
            reinterpret_cast<PFN_set_extras>(GetProcAddress(module, "dlssnr_call_set_extras"));
        evaluate_queue = reinterpret_cast<PFN_evaluate_queue>(
            GetProcAddress(module, "dlssnr_call_evaluate_queue"));
        // Optional: an older DLL has no peripheral compression, and then the layer runs without it
        // rather than refusing the whole feature over one extra entry.
        set_spatial =
            reinterpret_cast<PFN_set_spatial>(GetProcAddress(module, "dlssnr_call_set_spatial"));

        if (create == nullptr || evaluate == nullptr || evaluate_queue == nullptr ||
            release == nullptr) {
            error = "nvngx.dll_dlssnr.dll is missing the dlssnr_call_* exports this build needs";
            unload();
            return false;
        }

        return true;
    }
};

Runtime::Runtime() : impl_(std::make_unique<Impl>()) {}

Runtime::~Runtime() { shutdown(); }

bool Runtime::initialize(ID3D12Device* device, ID3D12GraphicsCommandList* cmd,
                         const std::wstring& module_dir, std::uint32_t width, std::uint32_t height,
                         const Settings& settings, std::string* error) {
    Impl& impl = *impl_;

    if (impl.failed) {
        if (error) {
            *error = impl.error;
        }
        return false;
    }

    if (device == nullptr || cmd == nullptr || width == 0 || height == 0) {
        impl.failed = true;
        impl.error = "invalid device, command list or extent";
        if (error) {
            *error = impl.error;
        }
        return false;
    }

    impl.device = device;
    impl.width = width;
    impl.height = height;
    impl.settings = settings;

    if (impl.module == nullptr && !impl.load_module(module_dir)) {
        impl.failed = true;
        if (error) {
            *error = impl.error;
        }
        return false;
    }

    impl.feature = impl.create(nullptr, nullptr, device, cmd, nullptr, width, height,
                               settings.preset, settings.intensity, settings.style,
                               settings.local_structure, settings.local_tone,
                               settings.skin_structure, settings.use_auto_mask, 0);

    if (impl.feature == nullptr) {
        impl.failed = true;
        impl.error = "the network declined to create a feature for this device";
        if (error) {
            *error = impl.error;
        }
        return false;
    }

    // The feather mask, if one was asked for before the feature existed. A failure here is not
    // fatal: the square then ends in a hard edge, which is what earlier builds did anyway.
    if (!impl.create_feather_mask(device, width)) {
        nr_trace("the feather mask could not be made: %s", impl.error.c_str());
        impl.error.clear();
    }
    return true;
}

bool Runtime::ready() const noexcept {
    return impl_ != nullptr && !impl_->failed && impl_->feature != nullptr;
}

// The queue-level evaluate. Everything the old command-list version did by hand - staging copies,
// barriers, the wait for the GPU - run_d3d12_queue does itself inside the DLL: it makes a list,
// records the network on it, submits it on the queue we hand it and signals. That is the same path
// the ReShade route uses, and unlike the command-list path it does not need a list the game owns.
bool Runtime::evaluate(ID3D12Device* device, ID3D12CommandQueue* queue, const Region& region,
                       bool reset) {
    Impl& impl = *impl_;

    if (!ready() || device == nullptr || queue == nullptr || region.resource == nullptr) {
        static std::atomic<uint32_t> declines{0};
        const uint32_t n = ++declines;
        if (n <= 3 || n % 5000 == 0) {
            nr_trace("evaluate declined: ready=%d device=%d queue=%d region=%d feature=%d failed=%d",
                     ready() ? 1 : 0, device != nullptr ? 1 : 0, queue != nullptr ? 1 : 0,
                     region.resource != nullptr ? 1 : 0, impl.feature != nullptr ? 1 : 0,
                     impl.failed ? 1 : 0);
        }
        return false;
    }

    if (region.width != impl.width || region.height != impl.height) {
        impl.error = "the eye region no longer matches the feature extent";
        return false;
    }

    // The texture is handed straight to the DLL with the eye's rectangle: the bridge twins only
    // that region, runs the network at its extent and copies the answer back to the same place.
    // No staging here - a copy of our own plus a wait for it on the render thread is what cost the
    // frame rate outright.
    //
    // Multi-layer runs the same call once per layer, each on the picture the previous one left:
    // `evaluate_queue` writes back in place, so layer 2 reads what layer 1 produced. `reset` is only
    // meaningful for the first layer - the later ones continue the same temporal history, which is
    // what makes the stack behave like one deeper network rather than N independent ones.
    const std::uint32_t layers = impl.settings.layer_count == 0
                                     ? 1u
                                     : (impl.settings.layer_count > 4 ? 4u
                                                                      : impl.settings.layer_count);
    int result = 0;
    for (std::uint32_t layer = 0; layer < layers; ++layer) {
        const Settings::Layer& override_settings = impl.settings.layer[layer];
        const float intensity = override_settings.intensity != 0.0f
                                    ? override_settings.intensity
                                    : impl.settings.intensity;
        const int style = override_settings.style >= 0 ? override_settings.style
                                                       : impl.settings.style;
        const float local_structure = override_settings.local_structure != 0.0f
                                          ? override_settings.local_structure
                                          : impl.settings.local_structure;
        const float local_tone = override_settings.local_tone != 0.0f
                                     ? override_settings.local_tone
                                     : impl.settings.local_tone;
        const float skin_structure = override_settings.skin_structure != 0.0f
                                         ? override_settings.skin_structure
                                         : impl.settings.skin_structure;
        const int use_auto_mask = override_settings.use_auto_mask >= 0
                                      ? override_settings.use_auto_mask
                                      : impl.settings.use_auto_mask;
        const bool first = layer == 0;
        result = impl.evaluate_queue(
            device, queue, impl.feature, nullptr, region.resource, region.resource, region.width,
            region.height, ((first && reset) || (first && impl.reset_pending)) ? 1 : 0, intensity,
            style, local_structure, local_tone, skin_structure, use_auto_mask, 1.0f, 1.0f,
            int(region.x), int(region.y), int(region.width), int(region.height), impl.feather_mask,
            int(D3D12_RESOURCE_STATE_COPY_SOURCE));
        ++impl.dll_calls;
        impl.last_dll_result = result;
        if (result != 1) {
            // A declined layer leaves the picture as the layers before it left it, which is still
            // the enhanced picture - so the frame is not lost, but the stack stops here.
            impl.error = "layer " + std::to_string(layer + 1) + " of " +
                         std::to_string(layers) + " declined this frame (result " +
                         std::to_string(result) + ")";
            break;
        }
    }
    impl.reset_pending = false;

    // NVSDK_NGX_Result_Success is 0x1, not 0.
    if (result != 1) {
        if (impl.error.empty()) {
            impl.error = "the network declined this frame (result " + std::to_string(result) + ")";
        }
        return false;
    }

    return true;
}

void Runtime::set_spatial(bool enabled, float centre_x, float centre_y, float work_x,
                           float work_y) {
    if (impl_ == nullptr || impl_->set_spatial == nullptr) {
        return;   // an older DLL: the layer then runs without peripheral compression
    }
    impl_->set_spatial(enabled ? 1 : 0, centre_x, centre_y, work_x, work_y);
}

void Runtime::set_feather(std::uint32_t feather_pixels) {
    if (impl_ == nullptr) {
        return;
    }
    // Recorded now, applied when the feature is (re)created: the mask is the feature extents size,
    // and the DLL allocates its own copy at the same moment.
    impl_->feather_pixels = feather_pixels;
}


void Runtime::shutdown() {
    if (impl_ == nullptr) {
        return;
    }
    Impl& impl = *impl_;
    impl.unload();
    impl.feature = nullptr;
    impl.device = nullptr;
    // Deliberately not `failed`: shutdown is also how a resize retires the old feature, and a
    // Runtime that refused every later initialize() because it had once been shut down could never
    // be rebuilt at the new extent. A real failure sets `failed` in initialize().
    impl.error.clear();
    impl.reset_pending = true;
}

const std::string& Runtime::last_error() const noexcept {
    static const std::string empty;
    if (impl_ == nullptr) {
        return empty;
    }
    const Impl& impl = *impl_;
    return impl.error;
}

std::uint64_t Runtime::dll_calls() const noexcept {
    return impl_ != nullptr ? impl_->dll_calls : 0;
}

int Runtime::last_dll_result() const noexcept {
    return impl_ != nullptr ? impl_->last_dll_result : 0;
}

}  // namespace xrfg::nr









