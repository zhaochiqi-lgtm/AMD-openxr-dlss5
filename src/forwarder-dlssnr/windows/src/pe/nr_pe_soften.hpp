#pragma once
// Scheme A: edge softening. The network's answer does not have the same brightness as the
// picture it replaces, and v4-subrect copies it back into the swapchain with a hard edge, which reads
// as a vertical step of about 4.5 LSB at the crop's border (measured on two captures; see
// docs/development scheme A: edge softening).
//
// This module blends the two over a band that runs inward from the crop's four edges:
//
//     w(d) = smoothstep(0, 1, d / band),  d = min(distance to each of the four edges)
//     out  = lerp(original, answer, w)
//
// At d = 0 (the outermost pixel of the crop) w is exactly 0, so that pixel is the original one bit
// for bit and the boundary cannot step. At d >= band the answer is untouched.
//
// Where it runs, and why here
// ---------------------------
// Inside the forwarder, on the recording the bridge already makes (nr_pe_session.cpp, the restricted
// branch of bridge_finish): the host cannot submit to this queue, the swapchain's B8G8R8A8 takes no
// UAV, and the DLL's own ControlMask needs two SPIR-V files this source tree does not ship. The
// picture is captured before the network runs and the blend is recorded after it, on the same queue,
// so the order is the submission order and nothing waits on the CPU.
//
// Encoding domain, not linear: this is a pure luminance seam of one hue in the near-white range, so
// blending the encoded codes changes no hue, and it avoids two conversions that could introduce an
// encoding error of their own. Both textures are the twin's format (B8G8R8A8_UNORM), never an sRGB
// view of the swapchain, so nothing is sRGB-encoded twice.
//
// Configured by the eighth line of nr_fovea.txt beside the module (0 or absent: off). The layer reads
// lines 1-7 only, so the same file serves both.

#include <d3d12.h>

#include <cstdint>
#include <memory>
#include <string>

namespace nr::pe {

class EdgeSoften {
  public:
    EdgeSoften();
    ~EdgeSoften();

    EdgeSoften(const EdgeSoften&) = delete;
    EdgeSoften& operator=(const EdgeSoften&) = delete;

    // The band in pixels, from nr_fovea.txt line 8 (NR_SOFTEN_BAND overrides it). 0: the pass is off
    // and nothing is allocated.
    static std::uint32_t configured_band();

    // Prepares the pipeline and the two scratch textures for a `w` x `h` rectangle of `format`.
    // `band` is clamped to half the shorter side, so the band can never eat the whole rectangle.
    bool ensure(ID3D12Device* device, std::uint32_t w, std::uint32_t h, DXGI_FORMAT format,
                std::uint32_t band, std::string* error);

    bool ready() const noexcept;

    // Copies the rectangle (x, y, w, h) out of `target`, leaving `target` in `state` again. Recorded
    // on the list that runs before the network.
    bool record_capture(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target,
                        D3D12_RESOURCE_STATES state, std::uint32_t x, std::uint32_t y,
                        std::uint32_t w, std::uint32_t h);

    // Blends the captured picture with `answer_state`'s resource (the twin the network wrote) into a
    // private texture, left as a copy source. `answer_state` is left as it was given.
    bool record_blend(ID3D12GraphicsCommandList* cmd, ID3D12Resource* answer,
                      D3D12_RESOURCE_STATES answer_state);

    // The blend result, to be copied into the swapchain's rectangle. Valid after record_blend.
    ID3D12Resource* blended() const noexcept;
    std::uint32_t width() const noexcept;
    std::uint32_t height() const noexcept;
    DXGI_FORMAT format() const noexcept;

    const std::string& last_error() const noexcept;
    void reset();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace nr::pe
