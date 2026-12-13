// Neural rendering on the images the layer already has.
//
// Why this exists
// ---------------
// DLSS 5's neural rendering needs four things per eye: colour, depth, motion vectors and a target.
// This layer has the colour and the target - they are the swapchain images it was already going to
// hand to the runtime - and nothing else. The VaM integration showed that colour alone is enough to
// get a correct picture: the network degrades to a spatial pass when it has no motion, which is
// worse than with guides but never wrong.
//
// So this module does exactly what dlssnr_nr.cpp does for VaM, at the one place both projects share:
// take an image, run the network, put the result back. No NGX, no DLSS, no depth, no game support
// needed - only an OpenXR swapchain, which every game in scope has.
//
// The network itself is not linked in. It is loaded from nvngx.dll_dlssnr.dll, the AMD build of the
// forwarder, whose exports are the ABI this file calls. That keeps the runtime out of the layer's
// link line and out of its build: the layer works without it, and NR is simply off.

#pragma once

#include <d3d12.h>

#include <cstdint>
#include <memory>
#include <string>

namespace xrfg::nr {

// What one eye looks like to the network: a rectangle inside a texture array slice. The layer has
// exactly this shape - the projection layer's subImage - so no conversion is needed on the way in.
struct Region {
    ID3D12Resource* resource{};
    std::uint32_t array_slice{};
    std::uint32_t x{};
    std::uint32_t y{};
    std::uint32_t width{};
    std::uint32_t height{};
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
    // State the resource is in when handed over, and the state the caller expects it back in. The
    // module transitions to COPY_SOURCE for the read and back afterwards, so the caller never has
    // to know NR ran at all.
    D3D12_RESOURCE_STATES state{D3D12_RESOURCE_STATE_RENDER_TARGET};
};

struct Settings {
    bool enabled{true};
    // The six controls the network takes. Defaults are the reference's own.
    float intensity{1.0f};
    int style{0};
    float local_structure{1.0f};
    float local_tone{1.0f};
    float skin_structure{-1.0f};
    int use_auto_mask{1};
    int preset{0};
    // How many times the network runs over the same eye, one after another. Each layer sees the
    // picture the previous one produced, so the effect compounds: layer 1 at a moderate intensity
    // followed by layer 2 at another is not the same as a single pass at the sum. Multi-layer costs
    // one full network evaluation per layer per eye and is therefore linear in frame time.
    // `layer[]` holds the per-layer overrides; a layer beyond `layer_count` is not run, and an
    // empty entry (all zeros) means "same as `intensity` above".
    std::uint32_t layer_count{1};
    struct Layer {
        float intensity{0.0f};     // 0: use Settings::intensity
        int style{-1};             // -1: use Settings::style
        float local_structure{0.0f};
        float local_tone{0.0f};
        float skin_structure{0.0f};
        int use_auto_mask{-1};
    };
    Layer layer[4]{};
};

// Owns the forwarder module and one feature per eye size. Construct once per device.
class Runtime final {
public:
    Runtime();
    ~Runtime();

    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // Loads nvngx.dll_dlssnr.dll from `module_dir` (the layer's own folder) and creates the feature
    // for `width` x `height`. Returns false and fills `error` on failure; a false Runtime is inert
    // and every later call is a no-op, so a missing DLL cannot break the game.
    bool initialize(ID3D12Device* device, ID3D12GraphicsCommandList* cmd,
                    const std::wstring& module_dir, std::uint32_t width, std::uint32_t height,
                    const Settings& settings, std::string* error);

    bool ready() const noexcept;

    // Runs the network on one eye, in place. The DLL makes its own command list, records the
    // network on it, submits it on `queue` and signals - so the caller needs nothing but a device, a
    // queue and the texture. That is the queue-level hand-over (Session::run_d3d12_queue), the same
    // path the ReShade route uses. The command-list path is deliberately not offered here: an
    // OpenXR layer never sees the game's list, and a recording made on a list of our own is never
    // executed by anyone.
    bool evaluate(ID3D12Device* device, ID3D12CommandQueue* queue, const Region& region, bool reset);

    // A feather mask for the network's square: `feather_pixels` of gradient inside each edge, so the
    // processed square does not end in a visible step. 0 removes it (a hard edge, the old
    // behaviour). The mask is made once for the feature's extent and reused; changing the width
    // after the feature exists needs a reinitialize.
    void set_feather(std::uint32_t feather_pixels);

    // Peripheral compression, DLSSNR's own foveation: the network sees the picture with its centre
    // at full density and the surround compressed, so the model extent shrinks and NOTHING is
    // blended - there is no seam because two pictures are never mixed. The DLL supplies neutral
    // guides when the caller has no motion vectors.
    void set_spatial(bool enabled, float centre_x, float centre_y, float work_x, float work_y);


    // Releases the feature and the module. Safe to call twice.
    void shutdown();

    const std::string& last_error() const noexcept;

    // How many times this runtime handed a frame to the DLL, and what the DLL last answered. The
    // DLL keeps a log of its own, but a count here is the only way to tell "the network declined"
    // from "we never asked" - from the outside those two look identical.
    std::uint64_t dll_calls() const noexcept;
    int last_dll_result() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace xrfg::nr


