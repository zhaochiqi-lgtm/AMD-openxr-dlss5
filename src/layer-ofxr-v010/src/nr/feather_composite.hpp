// The feather composite: the network's answer blended back over the picture it replaced.
//
// Why this exists
// ---------------
// DLSS-NR's answer does not have the same brightness and contrast as the picture it replaces -
// that is what it is for, and it is also why a hard border between the processed square and the
// untouched eye reads as a visible seam. The fix is to blend the two across a band, which is what
// this does.
//
// The DLL offers a ControlMask for this, but the shaders it needs (mask_pre_fp32.spv,
// runtime_control_mask.spv) are not in the source tree we build from and not in the shipped
// resource pack, so that door is closed. This is the host-side equivalent.
//
// Why a draw and not a compute dispatch: the eye is B8G8R8A8, which D3D12 gives no UAV. A render
// target it does support, so the composite is a fullscreen triangle writing an RTV while sampling
// three SRVs. The eye is copied aside first, because it cannot be read and written at once.
//
// Per frame, on the network's queue and with no CPU wait:
//
//     copy  eye -> before      (before the network)
//     network                  (in place on the eye)
//     copy  eye -> answer
//     draw  eye = lerp(before, answer, mask)
//
// Everything is on one queue, so the order is the submission order and nothing blocks.

#pragma once

#include <d3d12.h>

#include <cstdint>
#include <memory>
#include <string>

namespace xrfg::nr {

class FeatherComposite final {
public:
    FeatherComposite();
    ~FeatherComposite();

    FeatherComposite(const FeatherComposite&) = delete;
    FeatherComposite& operator=(const FeatherComposite&) = delete;

    // Prepares the pipeline, the mask and the two scratch textures for a `side` x `side` crop with
    // `feather_pixels` of gradient inside each edge. Returns false and fills `error` when the
    // shaders were not compiled in or the device refused something; the caller then runs without a
    // feather, which is a hard edge and nothing worse.
    // `side` is the crop's size (the mask's); `eye_width`/`eye_height` are the eye's, which the
    // backups are made at.
    bool ensure(ID3D12Device* device, std::uint32_t side, std::uint32_t eye_width,
                std::uint32_t eye_height, DXGI_FORMAT format, std::uint32_t feather_pixels,
                std::string* error);

    bool ready() const noexcept;

    // The crop side this composite was made for.
    std::uint32_t side() const noexcept;

    // The two halves, recorded on the caller's lists around the network. Both assume the eye is in
    // D3D12_RESOURCE_STATE_RENDER_TARGET on entry and leave it that way.
    // The picture is copied for the WHOLE eye, not only the crop: the peripheral gain reads it
    // outside the crop as well. `x`/`y`/`width`/`height` are the eye rectangle; the crop sits
    // inside it and is where the composite blends.
    bool record_backup(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target, std::uint32_t slice,
                       std::uint32_t x, std::uint32_t y, std::uint32_t width,
                       std::uint32_t height);

    // `x`/`y`/`width`/`height`: the eye rectangle. `crop_x`/`crop_y`/`crop_w`/`crop_h`: the crop
    // inside it. `outer_gain`: what the picture outside the crop is multiplied by (1 = unchanged).
    bool record_composite(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target,
                          std::uint32_t slice, std::uint32_t x, std::uint32_t y,
                          std::uint32_t width, std::uint32_t height, std::uint32_t crop_x,
                          std::uint32_t crop_y, std::uint32_t crop_w, std::uint32_t crop_h,
                          float outer_gain);

    const std::string& last_error() const noexcept;
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace xrfg::nr
