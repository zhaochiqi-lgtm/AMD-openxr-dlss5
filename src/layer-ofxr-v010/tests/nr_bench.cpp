// How long does one network pass actually take on the GPU?
//
// Why this exists
// ---------------
// nr_direct_test measures processor.process(), which submits the network to the queue and returns
// - so its "steady mean" is the CPU's recording time, and it hardly changes between 800x800 and
// 1600x1600. That is not the number that decides whether scheme C is affordable.
//
// This program submits a batch of passes, waits for the queue once at the end, and divides. The
// result is the GPU's time per pass, warm-up excluded. Same device, same texture, same DLL as the
// layer uses - only the measurement differs.
//
// Usage:  nr_nr_bench <width> <height> [passes]

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../src/nr/nr_runtime.hpp"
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

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    HANDLE event{};
    std::uint64_t value{};
};

bool gpu_init(Gpu& g) {
    ComPtr<IDXGIFactory4> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 d{};
        adapter->GetDesc1(&d);
        if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) { adapter.Reset(); continue; }
        log("[gpu] adapter: %ls", d.Description);
        break;
    }
    if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g.device)))) {
        return false;
    }
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(g.device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue)))) return false;
    if (FAILED(g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                IID_PPV_ARGS(&g.allocator)))) return false;
    if (FAILED(g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocator.Get(),
                                           nullptr, IID_PPV_ARGS(&g.list)))) return false;
    if (FAILED(g.list->Close())) return false;
    if (FAILED(g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence)))) return false;
    g.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    return g.event != nullptr;
}

bool wait_gpu(Gpu& g) {
    ++g.value;
    if (FAILED(g.queue->Signal(g.fence.Get(), g.value))) return false;
    if (g.fence->GetCompletedValue() < g.value) {
        if (FAILED(g.fence->SetEventOnCompletion(g.value, g.event))) return false;
        if (WaitForSingleObject(g.event, 120000) != WAIT_OBJECT_0) return false;
    }
    return SUCCEEDED(g.device->GetDeviceRemovedReason());
}

ComPtr<ID3D12Resource> make_target(Gpu& g, std::uint32_t w, std::uint32_t h) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = w;
    desc.Height = h;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    // ALLOW_RENDER_TARGET: the network's contract is RENDER_TARGET in and out.
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ComPtr<ID3D12Resource> out;
    if (FAILED(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                 D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                 IID_PPV_ARGS(&out)))) {
        return nullptr;
    }
    // COMMON -> RENDER_TARGET is the one transition every resource may enter.
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = out.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    g.allocator->Reset();
    g.list->Reset(g.allocator.Get(), nullptr);
    g.list->ResourceBarrier(1, &barrier);
    if (FAILED(g.list->Close())) return nullptr;
    ID3D12CommandList* lists[]{g.list.Get()};
    g.queue->ExecuteCommandLists(1, lists);
    if (!wait_gpu(g)) return nullptr;
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    std::uint32_t width = argc > 1 ? std::uint32_t(atoi(argv[1])) : 1600;
    std::uint32_t height = argc > 2 ? std::uint32_t(atoi(argv[2])) : width;
    const int passes = argc > 3 ? atoi(argv[3]) : 40;

    log("[bench] network pass timing at %ux%u, %d passes", width, height, passes);

    Gpu g;
    if (!gpu_init(g)) { log("[bench] no device"); return 1; }
    auto texture = make_target(g, width, height);
    if (!texture) { log("[bench] no texture"); return 1; }

    xrfg::nr::EyeProcessor processor;
    const std::uint32_t sizes[2]{width, height};
    std::string error;
    if (!processor.ensure(g.device.Get(), g.queue.Get(), g.list.Get(), xrfg::nr::module_directory(),
                          sizes, sizes + 1, 1, 0, &error)) {
        log("[bench] ensure failed: %s", error.c_str());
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

    // Warm-up: the first passes pay the shader compile and the network's own build. Wait until it
    // actually runs, then start measuring - otherwise the number is a build time, not a frame.
    int warm = 0;
    for (int i = 0; i < 1200 && warm < 3; ++i) {
        if (processor.process(region)) ++warm;
        else Sleep(100);
    }
    if (warm == 0) { log("[bench] the network never ran"); return 1; }
    if (!wait_gpu(g)) { log("[bench] gpu wait failed after warm-up"); return 1; }

    // The measurement: submit `passes` passes back to back, then wait once. The queue is FIFO, so
    // the elapsed wall time is the GPU's time for all of them plus one submission.
    const auto t0 = std::chrono::steady_clock::now();
    int submitted = 0;
    for (int i = 0; i < passes; ++i) {
        if (processor.process(region)) ++submitted;
    }
    const bool settled = wait_gpu(g);
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    if (!settled) { log("[bench] the device was lost"); return 1; }
    log("[bench] %d passes in %.2f ms -> %.3f ms per pass", submitted, ms,
        submitted ? ms / double(submitted) : 0.0);
    log("[bench] RESULT %ux%u %d %.3f", width, height, submitted,
        submitted ? ms / double(submitted) : 0.0);
    processor.reset();
    return 0;
}
