// The feather composite: the network's answer blended back over the picture it replaced.
//
// Why a draw and not a compute dispatch
// -------------------------------------
// The eye is a B8G8R8A8 swapchain image. D3D12 gives that format no UAV, so a compute pass cannot
// write it - attempting it is what removed the device. A render-target view it does support (the
// flat-colour probe has used one for a long time), so the composite is a fullscreen triangle with
// a pixel shader: RTV writes the eye, SRVs read the answer, the original and the mask.
//
// The eye cannot be read and written at once either, so the answer is copied aside first. Per
// frame, on the network's queue and with no CPU wait:
//
//     copy  eye -> before      (before the network)
//     network                  (in place on the eye)
//     copy  eye -> answer
//     draw  eye = lerp(before, answer, mask)
//
// Everything is on one queue, so the order is the submission order and nothing blocks.

#pragma once

namespace xrfg::nr::detail {

// Fullscreen-triangle vertex shader: three vertices from SV_VertexID, no vertex buffer.
extern const char kFeatherVS[];
extern const unsigned kFeatherVSSize;
// The composite pixel shader.
extern const char kFeatherPS[];
extern const unsigned kFeatherPSSize;

}  // namespace xrfg::nr::detail
