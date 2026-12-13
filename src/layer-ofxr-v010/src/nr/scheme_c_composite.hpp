// Scheme C's three stages around the network: crop, shrink, and the composite back.
//
// The scheme, per eye
// -------------------
//   1. crop the centre square (the sharp area) out of the eye          - record_crop
//   2. run the network on that crop, at the crop's own size
//   3. shrink the whole eye to the network's extent                    - record_shrink
//   4. run the network on that shrink
//   5. enlarge the reduced answer back over the eye                    - record_compose
//   6. put the sharp answer over the centre                            - record_compose
//
// Both networks are the same extent, so one Runtime serves both: that is the whole point of
// choosing one size. Two crops, two network passes and one composite per eye - four passes and two
// composites for both eyes.
//
// Why the boundary is not blended
// -------------------------------
// The two layers are the same network at two densities, so their tones differ by a few LSB
// (measured over ten photographs: mean 4.4, worst 10.5). A gradient across that difference is a
// soft band of wrong colour; a hard edge is a step. Neither is invisible, and the step can at
// least be put where the eye does not look. That is the scheme's choice, kept.
//
// Format: the eye is B8G8R8A8, which D3D12 gives no UAV, so every stage is a copy or a draw into
// an RTV while sampling SRVs.

#pragma once

#include <d3d12.h>

#include <cstdint>
#include <memory>
#include <string>

namespace xrfg::nr {

class SchemeCComposite final {
public:
    SchemeCComposite();
    ~SchemeCComposite();

    SchemeCComposite(const SchemeCComposite&) = delete;
    SchemeCComposite& operator=(const SchemeCComposite&) = delete;

    // `eye_w`/`eye_h`: the eye rectangle. `net`: the network's extent, both axes (square) - the
    // same for the sharp crop and the shrunk eye. `format`: the eye's.
    // Returns false and fills `error` when the shaders were not compiled in or the device refused
    // something; the caller then runs the single-network path rather than losing the frame.
    bool ensure(ID3D12Device* device, std::uint32_t eye_w, std::uint32_t eye_h, std::uint32_t net,
                DXGI_FORMAT format, std::string* error);

    bool ready() const noexcept;
    std::uint32_t net_side() const noexcept;

    // The two textures the network writes, and the eye-sized scratch the enlargement lands in.
    ID3D12Resource* sharp_input() const noexcept;
    ID3D12Resource* reduced_input() const noexcept;

    // Step 1: copy the eye's centre square into `sharp_input`. On the caller's list.
    bool record_crop(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target, std::uint32_t slice,
                     std::uint32_t eye_x, std::uint32_t eye_y, std::uint32_t sharp_x,
                     std::uint32_t sharp_y);

    // Step 3: shrink the whole eye into `reduced_input`, bilinear. On the caller's list.
    bool record_shrink(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target, std::uint32_t slice,
                       std::uint32_t eye_x, std::uint32_t eye_y, std::uint32_t eye_w,
                       std::uint32_t eye_h);

    // Steps 5 and 6: enlarge `reduced_input` over the eye, then copy `sharp_input` over the centre.
    // `sharp_x`/`sharp_y` are eye-relative. Leaves the eye in RENDER_TARGET.
    bool record_compose(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target, std::uint32_t slice,
                        std::uint32_t eye_x, std::uint32_t eye_y, std::uint32_t eye_w,
                        std::uint32_t eye_h, std::uint32_t sharp_x, std::uint32_t sharp_y);

    const std::string& last_error() const noexcept;
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace xrfg::nr
