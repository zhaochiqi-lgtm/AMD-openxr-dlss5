// Scheme C feasibility test: do two extents of the same network produce the same tone?
//
// The question this answers is the one that decides whether scheme C works at all:
//     the sharp centre is the network at full extent,
//     the soft surround is the network at a reduced extent, enlarged back.
// If those two outputs differ in brightness, the boundary between them is a luminance step
// (exactly the seam v4 already has). If they agree, it is only a sharpness step, which reads
// far less.
//
// Method: one D3D12 texture, filled with a known picture. Run the network over it at 1600x1600
// and again at 800x800 (the reduced extent), read both back, enlarge the second, and compare
// the two means inside the reduced picture's footprint. Both runs use their own Runtime, because
// a Runtime is built for one extent - which is also what the real integration would do.
//
// The picture is downloaded from a screenshot if given, else a synthetic gradient with structure.

#include <windows.h>
#include <wincodec.h>
#pragma comment(lib, "windowscodecs.lib")
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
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

// Load a JPEG/PNG through WIC as BGRA8, cropped to a square box. The picture the network sees
// must be a real frame: a synthetic one says nothing about how a game's picture behaves.
std::vector<std::uint8_t> load_picture(const wchar_t* path, std::uint32_t box, std::uint32_t* out_w,
                                      std::uint32_t* out_h) {
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) { /* already initialised is fine */ }
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))) {
        return {};
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path, nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnLoad, &decoder))) {
        return {};
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return {};
    UINT tw = 0, th = 0;
    frame->GetSize(&tw, &th);
    if (!tw || !th) return {};
    const std::uint32_t side = std::min({box, tw, th});
    const std::uint32_t x0 = (tw - side) / 2;
    const std::uint32_t y0 = (th - side) / 2;

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(factory->CreateFormatConverter(&conv))) return {};
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeCustom))) {
        return {};
    }
    std::vector<std::uint8_t> all(size_t(tw) * th * 4);
    if (FAILED(conv->CopyPixels(nullptr, UINT(tw * 4), UINT(all.size()), all.data()))) return {};

    std::vector<std::uint8_t> out(size_t(side) * side * 4);
    for (std::uint32_t y = 0; y < side; ++y) {
        memcpy(&out[size_t(y) * side * 4], &all[(size_t(y + y0) * tw + x0) * 4], size_t(side) * 4);
    }
    *out_w = side; *out_h = side;
    return out;
}
// A picture with a mild gradient and some structure: enough that a tone difference between two
// network outputs shows up as a mean difference rather than being swamped by flat areas.
std::vector<std::uint8_t> make_picture(std::uint32_t w, std::uint32_t h) {
    std::vector<std::uint8_t> px(size_t(w) * h * 4);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            auto* p = &px[(size_t(y) * w + x) * 4];
            const double fx = double(x) / double(w ? w : 1);
            const double fy = double(y) / double(h ? h : 1);
            const double base = 40.0 + 120.0 * fx + 40.0 * fy;
            const double checker = ((x / 32) ^ (y / 32)) & 1 ? 18.0 : -18.0;
            const double bar = (x % 200 < 12) ? 60.0 : 0.0;
            p[0] = std::uint8_t(std::clamp(base + checker, 0.0, 255.0));          // B
            p[1] = std::uint8_t(std::clamp(base * 0.9 + bar, 0.0, 255.0));        // G
            p[2] = std::uint8_t(std::clamp(base * 0.8 + checker, 0.0, 255.0));    // R
            p[3] = 255;
        }
    }
    return px;
}

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> alloc;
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
    if (!adapter) return false;

    if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g.device)))) {
        return false;
    }
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(g.device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue)))) return false;
    if (FAILED(g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                IID_PPV_ARGS(&g.alloc)))) return false;
    if (FAILED(g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.alloc.Get(),
                                           nullptr, IID_PPV_ARGS(&g.list)))) return false;
    if (FAILED(g.list->Close())) return false;
    if (FAILED(g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence)))) return false;
    g.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    return g.event != nullptr;
}

bool gpu_wait(Gpu& g) {
    ++g.value;
    if (FAILED(g.queue->Signal(g.fence.Get(), g.value))) return false;
    if (g.fence->GetCompletedValue() < g.value) {
        if (FAILED(g.fence->SetEventOnCompletion(g.value, g.event))) return false;
        if (WaitForSingleObject(g.event, 120000) != WAIT_OBJECT_0) return false;
    }
    return SUCCEEDED(g.device->GetDeviceRemovedReason());
}

// A texture the network may write into: ALLOW_RENDER_TARGET is required (a FLAG_NONE texture may
// not be transitioned to RENDER_TARGET at all on this driver).
ComPtr<ID3D12Resource> make_target(Gpu& g, std::uint32_t w, std::uint32_t h,
                                   D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COPY_DEST) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w; d.Height = h;
    d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ComPtr<ID3D12Resource> out;
    if (FAILED(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr,
                                                 IID_PPV_ARGS(&out)))) {
        return nullptr;
    }
    return out;
}

bool upload_into(Gpu& g, ID3D12Resource* target, std::uint32_t w, std::uint32_t h,
                 const std::vector<std::uint8_t>& pixels) {
    D3D12_RESOURCE_DESC td = target->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT rows = 0; UINT64 row_size = 0; UINT64 total = 0;
    g.device->GetCopyableFootprints(&td, 0, 1, 0, &fp, &rows, &row_size, &total);

    D3D12_HEAP_PROPERTIES uh{};
    uh.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC ud{};
    ud.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    ud.Width = total; ud.Height = 1; ud.DepthOrArraySize = 1; ud.MipLevels = 1;
    ud.SampleDesc.Count = 1; ud.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> up;
    if (FAILED(g.device->CreateCommittedResource(&uh, D3D12_HEAP_FLAG_NONE, &ud,
                                                 D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                 IID_PPV_ARGS(&up)))) {
        return false;
    }
    void* mapped = nullptr;
    if (FAILED(up->Map(0, nullptr, &mapped))) return false;
    memset(mapped, 0, size_t(total));
    for (std::uint32_t y = 0; y < h; ++y) {
        memcpy(static_cast<std::uint8_t*>(mapped) + size_t(y) * fp.Footprint.RowPitch,
               &pixels[size_t(y) * w * 4], size_t(w) * 4);
    }
    up->Unmap(0, nullptr);

    g.alloc->Reset();
    g.list->Reset(g.alloc.Get(), nullptr);

    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = target;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;   // already there: the upload is a copy

    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = target;
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    to.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = up.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    from.PlacedFootprint = fp;
    g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);

    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
    g.list->ResourceBarrier(1, &b);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    g.list->ResourceBarrier(1, &b);

    if (FAILED(g.list->Close())) return false;
    ID3D12CommandList* lists[]{g.list.Get()};
    g.queue->ExecuteCommandLists(1, lists);
    return gpu_wait(g);
}

std::vector<std::uint8_t> read_back(Gpu& g, ID3D12Resource* texture, std::uint32_t w, std::uint32_t h) {
    D3D12_RESOURCE_DESC td = texture->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT rows = 0; UINT64 row_size = 0; UINT64 total = 0;
    g.device->GetCopyableFootprints(&td, 0, 1, 0, &fp, &rows, &row_size, &total);

    D3D12_HEAP_PROPERTIES rh{};
    rh.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = total; rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
    rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> rb;
    if (FAILED(g.device->CreateCommittedResource(&rh, D3D12_HEAP_FLAG_NONE, &rd,
                                                 D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                 IID_PPV_ARGS(&rb)))) {
        return {};
    }

    g.alloc->Reset();
    g.list->Reset(g.alloc.Get(), nullptr);
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = texture;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    // The texture is handed to the network with state COPY_SOURCE and comes back the same way, so
    // it is already a copy source here. CopyResource cannot go Texture2D -> Buffer (it needs two
    // resources of the same type), which is why every earlier read-back came out as zeros: the copy
    // must be a CopyTextureRegion with the placed footprint.
    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = rb.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint = fp;
    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = texture;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;
    g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    if (FAILED(g.list->Close())) return {};
    ID3D12CommandList* lists[]{g.list.Get()};
    g.queue->ExecuteCommandLists(1, lists);
    if (!gpu_wait(g)) return {};

    D3D12_RANGE range{0, size_t(total)};
    void* mapped = nullptr;
    if (FAILED(rb->Map(0, &range, &mapped))) return {};
    std::vector<std::uint8_t> out(size_t(w) * h * 4);
    for (std::uint32_t y = 0; y < h; ++y) {
        memcpy(&out[size_t(y) * w * 4], static_cast<std::uint8_t*>(mapped) + size_t(y) * fp.Footprint.RowPitch,
               size_t(w) * 4);
    }
    rb->Unmap(0, nullptr);
    return out;
}

// Write a BGRA8 buffer as a binary PPM (P6, RGB) so the pictures can be looked at rather than
// only measured.
void write_ppm(const char* path, const std::vector<std::uint8_t>& bgra, std::uint32_t w,
               std::uint32_t h) {
    if (bgra.empty()) return;
    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") != 0 || !f) return;
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    std::vector<std::uint8_t> rgb(size_t(w) * h * 3);
    for (size_t i = 0, n = size_t(w) * h; i < n; ++i) {
        rgb[i * 3 + 0] = bgra[i * 4 + 2];
        rgb[i * 3 + 1] = bgra[i * 4 + 1];
        rgb[i * 3 + 2] = bgra[i * 4 + 0];
    }
    fwrite(rgb.data(), 1, rgb.size(), f);
    fclose(f);
}
double mean_of(const std::vector<std::uint8_t>& a) {
    if (a.empty()) return 0.0;
    double sum = 0.0;
    for (std::uint8_t v : a) sum += v;
    return sum / double(a.size());
}

// Channel means (B, G, R) over opaque pixels.
void channel_means(const std::vector<std::uint8_t>& a, double out[3]) {
    out[0] = out[1] = out[2] = 0.0;
    const size_t n = a.size() / 4;
    if (n == 0) return;
    for (size_t i = 0; i < n; ++i) {
        out[0] += a[i * 4 + 0];
        out[1] += a[i * 4 + 1];
        out[2] += a[i * 4 + 2];
    }
    out[0] /= double(n); out[1] /= double(n); out[2] /= double(n);
}

}  // namespace

int main(int argc, char** argv) {
    // Parameters from scheme_c.conf beside the exe (a path with spaces cannot go through argv
    // here without quoting rules that differ per caller): line 1 the soft layer's extent, line 2
    // the eye extent, line 3 the picture (UTF-8). Command line wins when given.
    std::uint32_t big = 1600, reduced = 800;
    std::string picture_path;
    {
        FILE* conf = nullptr;
        if (fopen_s(&conf, "scheme_c.conf", "rb") == 0 && conf) {
            char line[1024]{};
            if (fgets(line, sizeof line, conf)) reduced = std::uint32_t(atoi(line));
            if (fgets(line, sizeof line, conf)) big = std::uint32_t(atoi(line));
            if (fgets(line, sizeof line, conf)) {
                picture_path = line;
                while (!picture_path.empty() &&
                       (picture_path.back() == '\n' || picture_path.back() == '\r')) {
                    picture_path.pop_back();
                }
            }
            fclose(conf);
        }
    }
    if (argc > 1) reduced = std::uint32_t(atoi(argv[1]));
    if (argc > 2) picture_path = argv[2];
    if (argc > 3) big = std::uint32_t(atoi(argv[3]));
    log("[test] scheme C: network tone at %ux%u vs %ux%u (the soft surround), then compare",
        big, big, reduced, reduced);

    Gpu g;
    if (!gpu_init(g)) { log("[test] no device"); return 1; }

    // ---- the picture --------------------------------------------------------
    std::vector<std::uint8_t> picture_big;
    if (!picture_path.empty()) {
        // UTF-8 -> wide for WIC.
        const int n = MultiByteToWideChar(CP_UTF8, 0, picture_path.c_str(), -1, nullptr, 0);
        std::wstring wpath(size_t(n ? n - 1 : 0), L'\0');
        if (n > 1) MultiByteToWideChar(CP_UTF8, 0, picture_path.c_str(), -1, &wpath[0], n);
        std::uint32_t gw = 0, gh = 0;
        picture_big = load_picture(wpath.c_str(), big, &gw, &gh);
        log("[test] picture %s -> %ux%u", picture_path.c_str(), gw, gh);
        if (picture_big.empty()) { log("[test] could not decode the picture"); return 1; }
        if (gw != big) { big = gw; }   // the decoder clamps to the picture's smaller side
    } else {
        picture_big = make_picture(big, big);
    }
    // The reduced extent sees a downsampled copy, which is what a real downscale would hand it.
    std::vector<std::uint8_t> picture_small(size_t(reduced) * reduced * 4);
    for (std::uint32_t y = 0; y < reduced; ++y) {
        for (std::uint32_t x = 0; x < reduced; ++x) {
            const std::uint32_t sx = std::min(big - 1, x * big / reduced);
            const std::uint32_t sy = std::min(big - 1, y * big / reduced);
            memcpy(&picture_small[(size_t(y) * reduced + x) * 4],
                   &picture_big[(size_t(sy) * big + sx) * 4], 4);
        }
    }

    auto run_one = [&](std::uint32_t extent, const std::vector<std::uint8_t>& pixels,
                       const char* label) -> std::vector<std::uint8_t> {
        auto tex = make_target(g, extent, extent);
        if (!tex) { log("[%s] no texture", label); return {}; }
        if (!upload_into(g, tex.Get(), extent, extent, pixels)) {
            log("[%s] upload failed", label);
            return {};
        }

        xrfg::nr::Runtime runtime;
        std::string error;
        const auto dir = xrfg::nr::module_directory();
        xrfg::nr::Settings settings{};
        const auto t0 = std::chrono::steady_clock::now();
        if (!runtime.initialize(g.device.Get(), g.list.Get(), dir, extent, extent, settings, &error)) {
            log("[%s] initialize failed: %s", label, error.c_str());
            return {};
        }
        const auto t1 = std::chrono::steady_clock::now();
        log("[%s] built in %.1f s", label,
            std::chrono::duration<double>(t1 - t0).count());

        xrfg::nr::Region region{};
        region.resource = tex.Get();
        region.array_slice = 0;
        region.x = 0; region.y = 0;
        region.width = extent; region.height = extent;
        region.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        region.state = D3D12_RESOURCE_STATE_RENDER_TARGET;

        // The first frames are declined while the background build finishes; run until it does.
        int ran = 0;
        for (int i = 0; i < 1500; ++i) {
            const bool ok = runtime.evaluate(g.device.Get(), g.queue.Get(), region, i == 0);
            if (ok) {
                ++ran;
                if (ran >= 3) break;
            }
            if (i % 100 == 99) log("[%s] waiting for the build (%.0f s)", label, i * 0.1);
            Sleep(100);
        }
        log("[%s] evaluations that ran the network: %d", label, ran);
        if (ran == 0) return {};
        // The network submits on this queue and signals its own fence; a barrier-free wait on a
        // fresh signal of ours is ordered behind it because the queue is FIFO.
        gpu_wait(g);
        gpu_wait(g);
        return read_back(g, tex.Get(), extent, extent);
    };

    auto out_big = run_one(big, picture_big, "big");
    auto out_small = run_one(reduced, picture_small, "reduced");

    if (out_big.empty() || out_small.empty()) {
        log("[test] one of the two runs produced nothing");
        return 1;
    }

    // ---- compare ------------------------------------------------------------
    // The soft surround would be the reduced result enlarged to the big grid. Compare the two at
    // the reduced grid's resolution: average the big result down to it, then compare means.
    std::vector<std::uint8_t> big_at_small(size_t(reduced) * reduced * 4);
    for (std::uint32_t y = 0; y < reduced; ++y) {
        for (std::uint32_t x = 0; x < reduced; ++x) {
            const std::uint32_t bx = std::min(big - 1, x * big / reduced);
            const std::uint32_t by = std::min(big - 1, y * big / reduced);
            memcpy(&big_at_small[(size_t(y) * reduced + x) * 4],
                   &out_big[(size_t(by) * big + bx) * 4], 4);
        }
    }

    double m_full[3], m_small[3], m_src[3];
    channel_means(big_at_small, m_full);
    channel_means(out_small, m_small);
    channel_means(picture_small, m_src);

    log("[test] mean (B,G,R)  source       %7.2f %7.2f %7.2f", m_src[0], m_src[1], m_src[2]);
    log("[test] mean (B,G,R)  network@%u  %7.2f %7.2f %7.2f", big, m_full[0], m_full[1], m_full[2]);
    log("[test] mean (B,G,R)  network@%u  %7.2f %7.2f %7.2f", reduced, m_small[0], m_small[1], m_small[2]);
    log("[test] delta between the two network extents: %+.2f %+.2f %+.2f LSB",
        m_small[0] - m_full[0], m_small[1] - m_full[1], m_small[2] - m_full[2]);
    write_ppm("scheme_c_full.ppm", out_big, big, big);
    write_ppm("scheme_c_reduced.ppm", out_small, reduced, reduced);
    write_ppm("scheme_c_source.ppm", picture_big, big, big);
    log("[test] wrote the three PPMs");

    // The seam, made visible: a composite exactly as scheme C would build it -- the sharp centre
    // pasted over the soft surround, enlarged back to the full grid -- with the boundary drawn
    // where it would be. This is the picture to look at.
    {
        std::vector<std::uint8_t> soft(big * big * 4);
        for (std::uint32_t y = 0; y < big; ++y) {
            for (std::uint32_t x = 0; x < big; ++x) {
                const std::uint32_t sx = std::min(reduced - 1, x * reduced / big);
                const std::uint32_t sy = std::min(reduced - 1, y * reduced / big);
                memcpy(&soft[(size_t(y) * big + x) * 4],
                       &out_small[(size_t(sy) * reduced + sx) * 4], 4);
            }
        }
        // The centre square is the sharp layer; the rest keeps the soft one.
        // Half the picture: the centre half is the sharp layer, the rim the soft one. A ratio of
        // the full extent would cover the picture completely and show no boundary at all.
        const std::uint32_t sharp = std::max<std::uint32_t>(64, big / 2);
        const std::uint32_t c0 = (big - sharp) / 2, c1 = c0 + sharp;
        std::vector<std::uint8_t> composite = soft;
        for (std::uint32_t y = 0; y < big; ++y) {
            for (std::uint32_t x = 0; x < big; ++x) {
                if (x >= c0 && x < c1 && y >= c0 && y < c1) {
                    memcpy(&composite[(size_t(y) * big + x) * 4],
                           &out_big[(size_t(y) * big + x) * 4], 4);
                }
            }
        }
        write_ppm("scheme_c_composite.ppm", composite, big, big);

        // A marker copy: the same composite with a 2 px outline on the boundary, so the eye can
        // find the seam it is being asked to judge.
        std::vector<std::uint8_t> marked = composite;
        for (std::uint32_t y = 0; y < big; ++y) {
            for (std::uint32_t x = 0; x < big; ++x) {
                const bool edge = (x == c0 || x == c1 - 1) && y >= c0 && y < c1;
                const bool edge2 = (y == c0 || y == c1 - 1) && x >= c0 && x < c1;
                if (edge || edge2) {
                    auto* p = &marked[(size_t(y) * big + x) * 4];
                    p[0] = 0; p[1] = 0; p[2] = 255; p[3] = 255;   // red outline
                }
            }
        }
        write_ppm("scheme_c_composite_marked.ppm", marked, big, big);
        log("[test] wrote the composite and the marked composite");
    }
    return 0;
}
