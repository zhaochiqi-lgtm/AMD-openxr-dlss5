// nr_bench: the cost of one frame of the network, with nothing else in the room.
//
// No VR, no game, no capture: a headless D3D11 device on the same adapter, the bridge's own Vulkan
// device beside it, three shared images, and 60 recorded frames timed around the hand-over. This is the
// number that decides whether DLSSNR is affordable inside a VR frame budget at all.
//
//   nr_bench <tree> <width> <height> [frames]
//     tree   the folder that holds dlssnr-amd/
// nr_runtime.hpp (not nr_graph.cpp): this tool links the library the game links, so the numbers are the
// same code. Including nr_graph.cpp here would define every NrSession symbol twice.
#include "nr_runtime.hpp"
#include "nr_pe_bridge.hpp"
#include "nr_pipeline_binary.hpp"

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

static void configure_aco(const std::string& root) {
    const std::string data = root + "/dlssnr-amd", bundle = data + "/aco";
    std::map<std::string, std::string> aliases;
    if (FILE* f = std::fopen((bundle + "/shell-aliases.txt").c_str(), "r")) {
        char a[128], b[128];
        while (std::fscanf(f, "%127s %127s", a, b) == 2) aliases[a] = b;
        std::fclose(f);
    }
    nr::binary::configure(bundle, {bundle + "/shell", data + "/shaders", data + "/shaders/temporal"},
                          data + "/aco-cache", std::move(aliases));
}

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: nr_bench <tree> <width> <height> [frames]\n");
        return 2;
    }
    const std::string root = argv[1];
    const uint32_t w = uint32_t(std::atoi(argv[2])), h = uint32_t(std::atoi(argv[3]));
    const int frames = argc > 4 ? std::atoi(argv[4]) : 60;

    nr::set_log_sink([](const char* line) { std::fprintf(stderr, "[nr] %s\n", line); });

    ID3D11Device* dev11 = nullptr;
    ID3D11DeviceContext* ctx11 = nullptr;
    D3D_FEATURE_LEVEL level = {};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev11,
                                 &level, &ctx11))) {
        std::fprintf(stderr, "nr_bench: no D3D11 device\n");
        return 1;
    }
    LUID luid = {};
    {
        IDXGIDevice* dx = nullptr;
        IDXGIAdapter* ad = nullptr;
        DXGI_ADAPTER_DESC desc = {};
        if (SUCCEEDED(dev11->QueryInterface(IID_PPV_ARGS(&dx))) && dx && SUCCEEDED(dx->GetAdapter(&ad)) && ad &&
            SUCCEEDED(ad->GetDesc(&desc)))
            luid = desc.AdapterLuid;
        if (ad) ad->Release();
        if (dx) dx->Release();
    }

    configure_aco(root);
    std::string why;
    nr::pe::bridge::Device* bdev = nr::pe::bridge::Device::get(luid, &why);
    if (!bdev) {
        std::fprintf(stderr, "nr_bench: bridge refused the GPU: %s\n", why.c_str());
        return 1;
    }
    nr::pe::bridge::Image colour{}, motion{}, answer{};
    if (!bdev->create_d3d11(dev11, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, &colour, &why) ||
        !bdev->create_d3d11(dev11, w, h, DXGI_FORMAT_R16G16_FLOAT, &motion, &why) ||
        !bdev->create_d3d11(dev11, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, &answer, &why)) {
        std::fprintf(stderr, "nr_bench: shared images: %s\n", why.c_str());
        return 1;
    }
    // A still, mid-grey frame and a zero motion field: the "video DLSS" case, no engine data at all.
    {
        ID3D11Texture2D* t[2] = {nullptr, nullptr};
        if (SUCCEEDED(colour.d3d->QueryInterface(IID_PPV_ARGS(&t[0]))) && t[0]) {
            ID3D11RenderTargetView* rtv = nullptr;
            // The shared images are SHADER_RESOURCE only; clear through a private twin is overkill here -
            // CopyResource from a cleared staging texture is enough to give the network something to read.
            D3D11_TEXTURE2D_DESC d = {};
            t[0]->GetDesc(&d);
            d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            d.MiscFlags = 0;
            ID3D11Texture2D* twin = nullptr;
            if (SUCCEEDED(dev11->CreateTexture2D(&d, nullptr, &twin)) && twin) {
                if (SUCCEEDED(dev11->CreateRenderTargetView(twin, nullptr, &rtv)) && rtv) {
                    const float grey[4] = {0.18f, 0.18f, 0.18f, 1.0f};
                    ctx11->ClearRenderTargetView(rtv, grey);
                    ctx11->CopyResource(t[0], twin);
                    rtv->Release();
                }
                twin->Release();
            }
            t[0]->Release();
        }
    }

    nr::HostDevice host = {};
    host.instance = bdev->handles().instance;
    host.physical = bdev->handles().physical;
    host.device = bdev->handles().device;
    host.queue = bdev->queue();
    host.queue_family = bdev->family();
    host.pipeline_robustness = bdev->pipeline_robustness_enabled();
    host.buffer_device_address = true;
    host.arch = bdev->arch();
    host.queue_lock = [bdev] { bdev->lock(); };
    host.queue_unlock = [bdev] { bdev->unlock(); };

    nr::RuntimeConfig config;
    config.root = root;
    config.width = w;
    config.height = h;
    config.colour_format = VK_FORMAT_R16G16B16A16_SFLOAT;
    config.network = -1;
    config.layers = -1;

    std::unique_ptr<nr::Runtime> runtime;
    const auto build_start = std::chrono::steady_clock::now();
    try {
        nr::TemporalConfig temporal;
        temporal.enable = true;
        runtime = std::make_unique<nr::Runtime>(host, config, nr::ControlMaskConfig{}, temporal);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "nr_bench: the network was refused: %s\n", e.what());
        return 1;
    }
    const double build_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - build_start).count();
    std::fprintf(stderr, "nr_bench: built in %.0f ms at %ux%u\n", build_ms, w, h);

    double total = 0.0, worst = 0.0;
    int ran = 0;
    for (int i = 0; i < frames; ++i) {
        nr::pe::bridge::Job* job = bdev->begin(&why, runtime.get());
        if (!job) {
            std::fprintf(stderr, "nr_bench: no recording: %s\n", why.c_str());
            break;
        }
        const uint64_t gen = bdev->generation(job);
        VkCommandBuffer cmd = bdev->command_buffer(job);
        nr::EngineFrame frame;
        frame.colour.image = colour.image;
        frame.colour.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        frame.colour.width = w;
        frame.colour.height = h;
        frame.colour.usage = colour.usage;
        frame.motion.image = motion.image;
        frame.motion.format = VK_FORMAT_R16G16_SFLOAT;
        frame.motion.width = w;
        frame.motion.height = h;
        frame.motion.usage = motion.usage;
        frame.motion_scale_x = 1.0f / float(w);
        frame.motion_scale_y = 1.0f / float(h);
        frame.target.image = answer.image;
        frame.target.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        frame.target.width = w;
        frame.target.height = h;
        frame.target.usage = answer.usage;
        frame.feature = 0;
        const auto t0 = std::chrono::steady_clock::now();
        bool applied = false;
        unsigned dispatches = 0;
        try {
            nr::Controls controls;
            const nr::EngineResult result = runtime->record_engine(cmd, frame, controls);
            applied = result.frame.applied;
            dispatches = result.frame.network_dispatches;
        } catch (const std::exception& e) {
            bdev->abort(job);
            std::fprintf(stderr, "nr_bench: recording threw: %s\n", e.what());
            break;
        }
        if (!applied) {
            bdev->abort(job);
            std::fprintf(stderr, "nr_bench: the network did not apply frame %d\n", i);
            break;
        }
        if (!bdev->end(job, &why)) {
            std::fprintf(stderr, "nr_bench: end: %s\n", why.c_str());
            break;
        }
        if (!bdev->run_between(ctx11, job, gen)) {
            std::fprintf(stderr, "nr_bench: hand-over failed on frame %d\n", i);
            break;
        }
        // The hand-over's own wait is supposed to have covered the GPU by now. wait_idle is the second
        // opinion: if the two numbers differ, the wait in run_between did not reach the network's submits.
        bdev->wait_idle();
        if (i < 3) std::fprintf(stderr, "nr_bench: frame %d applied=%d dispatches=%u\n", i, (int)applied, dispatches);
        if (i >= 3) {   // the first frames include the history's first build
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            total += ms;
            if (ms > worst) worst = ms;
            ++ran;
        }
    }
    if (ran)
        std::fprintf(stderr, "nr_bench: %d frames, average %.2f ms, worst %.2f ms at %ux%u\n", ran, total / ran, worst, w, h);
    else
        std::fprintf(stderr, "nr_bench: no frame completed\n");
    return ran ? 0 : 1;
}
