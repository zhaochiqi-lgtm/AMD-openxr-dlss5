// A direct measurement of the neural rendering runtime, with no game and no OpenXR.
//
// Why this exists
// ---------------
// Chasing this inside the game was the wrong order. Every question - does the network run, how
// long does it take, does the output differ from the input - needs one answer per run of the game,
// and the answers were all confounded by the layer, the compositor and the frame pacing.
//
// This harness creates a D3D12 device of its own, makes a texture, fills it with a known pattern,
// runs the network over it and reports the GPU time and whether the pixels changed. If the numbers
// here are right, anything wrong afterwards is in the layer's plumbing; if they are not, nothing
// above this matters.

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../src/nr/eye_processor.hpp"

using Microsoft::WRL::ComPtr;

namespace {

void log(const char* format, ...) {
    char text[2048]{};
    va_list args;
    va_start(args, format);
    vsnprintf_s(text, sizeof text, _TRUNCATE, format, args);
    va_end(args);
    printf("%s\n", text);
    fflush(stdout);
}

// A CPU-readable texture with a gradient and some hard edges: enough structure that a working
// network's output is visibly different from a copy of the input, and enough noise that a broken
// one cannot accidentally look right.
std::vector<std::uint8_t> make_source(std::uint32_t width, std::uint32_t height) {
    std::vector<std::uint8_t> pixels(size_t(width) * height * 4);

    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            auto* pixel = &pixels[(size_t(y) * width + x) * 4];

            // A checkerboard with a gradient over it: high-frequency content, so a network that
            // blurs everything is obvious in the checksum.
            const std::uint8_t checker = ((x / 16) ^ (y / 16)) & 1 ? 200 : 60;
            pixel[0] = std::uint8_t(checker);
            pixel[1] = std::uint8_t((x * 255) / (width ? width : 1));
            pixel[2] = std::uint8_t((y * 255) / (height ? height : 1));
            pixel[3] = 255;
        }
    }

    return pixels;
}

std::uint64_t checksum(const std::uint8_t* data, size_t bytes) {
    // FNV-1a: cheap, and any change at all changes the value.
    std::uint64_t hash = 1469598103934665603ull;
    for (size_t i = 0; i < bytes; ++i) {
        hash ^= data[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

}  // namespace

int main(int argc, char** argv) {
    std::uint32_t width = 2521;
    std::uint32_t height = 2540;

    if (argc >= 3) {
        width = std::uint32_t(atoi(argv[1]));
        height = std::uint32_t(atoi(argv[2]));
    }

    log("[test] neural rendering, %ux%u", width, height);

    // ---- device ------------------------------------------------------------------------------
    ComPtr<IDXGIFactory4> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        log("[test] no DXGI factory");
        return 1;
    }

    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
            continue;
        }
        log("[test] adapter: %ls", desc.Description);
        break;
    }

    ComPtr<ID3D12Device> device;
    if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
        log("[test] no D3D12 device");
        return 1;
    }

    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue;
    if (FAILED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)))) {
        log("[test] no command queue");
        return 1;
    }

    // ---- a texture to work on ----------------------------------------------------------------
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    // ALLOW_RENDER_TARGET is not optional: the network's contract is RENDER_TARGET in, and a
    // texture created with FLAG_NONE may not be transitioned to that state at all. On this driver
    // doing so makes Close() answer E_INVALIDARG, and submitting that list removes the device -
    // which is what every earlier run of this test hit before it ever reached the network.
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

    ComPtr<ID3D12Resource> texture;
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                               D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                               IID_PPV_ARGS(&texture)))) {
        log("[test] could not create the texture");
        return 1;
    }

    // Upload the pattern. The layout comes from D3D12 itself (GetCopyableFootprints) rather than
    // being guessed: the placed footprint's row pitch and the buffer's total size both have
    // alignment rules, and a wrong total is a device removal, not a failed call.
    const auto source = make_source(width, height);
    const size_t tight_row = size_t(width) * 4;

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT row_count = 0;
    UINT64 row_size = 0;
    UINT64 upload_size = 0;
    device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, &row_count, &row_size, &upload_size);

    std::vector<std::uint8_t> padded(size_t(upload_size), 0);
    for (std::uint32_t y = 0; y < height; ++y) {
        memcpy(&padded[size_t(y) * footprint.Footprint.RowPitch],
               &source[size_t(y) * tight_row], tight_row);
    }

    ComPtr<ID3D12Resource> upload;
    D3D12_RESOURCE_DESC upload_desc{};
    upload_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    upload_desc.Width = upload_size;
    upload_desc.Height = 1;
    upload_desc.DepthOrArraySize = 1;
    upload_desc.MipLevels = 1;
    upload_desc.SampleDesc.Count = 1;
    upload_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    D3D12_HEAP_PROPERTIES upload_heap{};
    upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;

    if (FAILED(device->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &upload_desc,
                                               D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                               IID_PPV_ARGS(&upload)))) {
        log("[test] could not create the upload buffer");
        return 1;
    }

    void* mapped{};
    upload->Map(0, nullptr, &mapped);
    memcpy(mapped, padded.data(), padded.size());
    upload->Unmap(0, nullptr);

    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
    device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                              IID_PPV_ARGS(&list));
    device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));

    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = texture.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    to.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = upload.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    from.PlacedFootprint = footprint;

    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);

    // The texture was created in COPY_DEST and the network expects RENDER_TARGET. Straight there
    // in one barrier is rejected by this driver's validation (measured on a 256x256 texture with
    // no other command recorded: COPY_DEST -> RENDER_TARGET makes Close() answer E_INVALIDARG,
    // while -> COMMON and -> PIXEL_SHADER_RESOURCE are both fine). Two steps through COMMON, the
    // state every resource may enter, are accepted. And never submit a list that failed to close:
    // that is what removed the device on every earlier run.
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = texture.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
    list->ResourceBarrier(1, &barrier);

    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    list->ResourceBarrier(1, &barrier);

    const HRESULT closed = list->Close();
    if (FAILED(closed)) {
        log("[test] the upload list would not close (hr=0x%08X); not submitting", unsigned(closed));
        return 1;
    }

    ID3D12CommandList* lists[]{list.Get()};
    queue->ExecuteCommandLists(1, lists);
    queue->Signal(fence.Get(), 1);
    if (fence->GetCompletedValue() < 1) {
        fence->SetEventOnCompletion(1, event);
        WaitForSingleObject(event, 30000);
    }

    {
        const HRESULT r = device->GetDeviceRemovedReason();
        log("[test] after upload: device reason 0x%08X %s", unsigned(r),
            r == S_OK ? "(alive)" : "(REMOVED)");
        if (FAILED(r)) {
            return 1;
        }
    }

    log("[test] source uploaded");

    // ---- run the network ---------------------------------------------------------------------
    xrfg::nr::EyeProcessor processor;
    std::string error;

    const auto module_dir = [] {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring out{path};
        const auto slash = out.find_last_of(L'\\');
        if (slash != std::wstring::npos) {
            out.resize(slash);
        }
        return out;
    }();

    // Check the device is alive before asking for an allocator: the removed code above means the
    // allocator failure may be a symptom, not the cause.
    {
        const HRESULT removed = device->GetDeviceRemovedReason();
        log("[test] device removed reason: 0x%08X  %s", unsigned(removed),
            removed == S_OK ? "(device is alive)" : "(DEVICE IS REMOVED)");
    }

    const auto t_init0 = std::chrono::steady_clock::now();
    // Pass nullptr: ensure() creates its own command list. Handing it the test own list made
    // ensure_commands create a second one over the same allocator, and the device was gone by the
    // time the allocator was asked for.
    // crop_width 0: the network runs on the whole texture. The scheme-C comparison needs two
    // features at two extents, so a fixed crop would hide the difference.
    const bool ready = processor.ensure(device.Get(), queue.Get(), nullptr, module_dir,
                                        &width, &height, 1, 0, &error);
    const auto t_init1 = std::chrono::steady_clock::now();

    log("[test] ensure: %s  (%.1f ms)  %s", ready ? "ready" : "FAILED",
        std::chrono::duration<double, std::milli>(t_init1 - t_init0).count(),
        ready ? "" : error.c_str());

    if (!ready) {
        return 1;
    }

    xrfg::nr::Region region{};
    region.resource = texture.Get();
    region.array_slice = 0;
    region.x = 0;
    region.y = 0;
    region.width = width;
    region.height = height;
    region.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    region.state = D3D12_RESOURCE_STATE_RENDER_TARGET;

    // A few frames, so the first one pays the shader compile and the rest show the steady state.
    // The network is built in the background (ACO compiles its machine code and the weights are
    // uploaded), and that takes tens of seconds on a cold pipeline cache: the first frames are
    // declined while it runs. Wait for the first run rather than measuring only the build.
    int ran_count = 0;
    double ran_ms_sum = 0.0;
    const auto wait_started = std::chrono::steady_clock::now();
    for (int i = 0; i < 1200; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        const bool ran = processor.process(region);
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

        if (ran) {
            ++ran_count;
            if (ran_count > 1) {                 // the first run includes the shader warm-up
                ran_ms_sum += ms;
            }
        }
        if (i < 12 || (ran && ran_count <= 15)) {
            log("[test] frame %d: %s  %.2f ms", i, ran ? "ran" : "declined", ms);
        }
        if (ran_count >= 8) {
            break;
        }
        if (i % 20 == 19) {
            const auto waited = std::chrono::duration<double>(
                std::chrono::steady_clock::now() - wait_started).count();
            log("[test] waiting for the network to build: %.0f s", waited);
        }
        Sleep(100);
    }
    log("[test] frames that ran the network: %d, steady mean %.2f ms",
        ran_count, ran_count > 1 ? ran_ms_sum / (ran_count - 1) : 0.0);
    if (ran_count == 0) {
        log("[test] the network never ran; the checksum below is the uploaded source");
    }

    // ---- read the result back ----------------------------------------------------------------
    ComPtr<ID3D12Resource> readback;
    D3D12_RESOURCE_DESC readback_desc = desc;
    readback_desc.Flags = D3D12_RESOURCE_FLAG_NONE;

    D3D12_HEAP_PROPERTIES readback_heap{};
    readback_heap.Type = D3D12_HEAP_TYPE_READBACK;

    if (SUCCEEDED(device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE,
                                                  &readback_desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                  nullptr, IID_PPV_ARGS(&readback)))) {
        allocator->Reset();
        list->Reset(allocator.Get(), nullptr);

        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        list->ResourceBarrier(1, &barrier);
        list->CopyResource(readback.Get(), texture.Get());
        const HRESULT rclosed = list->Close();
        if (FAILED(rclosed)) {
            log("[test] readback list would not close (hr=0x%08X)", unsigned(rclosed));
            processor.reset();
            return 1;
        }

        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence.Get(), 2);
        if (fence->GetCompletedValue() < 2) {
            fence->SetEventOnCompletion(2, event);
            WaitForSingleObject(event, 30000);
        }

        D3D12_RANGE range{0, size_t(footprint.Footprint.RowPitch) * height};
        void* pixels{};
        if (SUCCEEDED(readback->Map(0, &range, &pixels))) {
            // Compare the tight rows only: the readback has the same padding.
            std::vector<std::uint8_t> readback_tight(size_t(width) * height * 4);
            for (std::uint32_t y = 0; y < height; ++y) {
                memcpy(&readback_tight[size_t(y) * tight_row],
                       static_cast<const std::uint8_t*>(pixels) +
                           size_t(y) * footprint.Footprint.RowPitch,
                       tight_row);
            }
            const auto after = checksum(readback_tight.data(), readback_tight.size());
            const auto before = checksum(source.data(), source.size());

            log("[test] checksum: before %016llX  after %016llX  %s",
                static_cast<unsigned long long>(before),
                static_cast<unsigned long long>(after),
                before == after ? "IDENTICAL (network did not change the picture)" : "CHANGED");
            readback->Unmap(0, nullptr);
        }
    }

    processor.reset();
    return 0;
}




