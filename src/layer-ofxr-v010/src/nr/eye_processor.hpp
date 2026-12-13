// Glue between the layer's frame-generation path and xrfg::nr::Runtime.
//
// Why this is a separate file
// ---------------------------
// openxr_layer.cpp is 4400 lines and every line of it is about OpenXR. Putting the neural
// rendering call inline would make the one place that matters impossible to find. This file owns
// the two facts the layer should not have to know: that the network reads a single-slice texture
// we have to build from an array slice, and that a declined frame must leave the original picture
// alone rather than black it out.

#pragma once

#include "nr_runtime.hpp"

#include <d3d12.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace xrfg::nr {

// One swapchain's neural rendering state: the network feature and the per-eye regions it works on.
//
// Created lazily on the first frame the layer offers, because a swapchain's format and extent are
// only known after it is created and can change on a resize (which tears this down again).
class EyeProcessor final {
public:
    EyeProcessor();
    ~EyeProcessor();

    EyeProcessor(const EyeProcessor&) = delete;
    EyeProcessor& operator=(const EyeProcessor&) = delete;

    // Prepares the network for this eye size. Returns false and fills `error` on failure; after a
    // failure every later call returns false without touching anything, so a bad device or a
    // missing DLL costs one log line and never a broken frame.
    //
    // `crop_width`: 0 runs the network on the whole eye. A non-zero width builds it for a centred
    // square of that size instead - fixed foveation, the same trade the VaM integration makes
    // (2015x2030 6.69 ms -> 1600x1600 4.28 ms -> 1200x1200 2.69 ms on the same GPU). The crop is
    // always a square, centred in the eye, and cannot exceed the eye's smaller side.
    bool ensure(ID3D12Device* device, ID3D12CommandQueue* queue,
                ID3D12GraphicsCommandList* cmd, const std::wstring& module_dir,
                const std::uint32_t* widths, const std::uint32_t* heights, std::size_t count,
                std::uint32_t crop_width, std::string* error);

    // Runs the network over one eye, in place. `region` names the eye's rectangle inside the
    // swapchain image (the eyes of a double-wide image are two rectangles of the same texture, not
    // two textures). Only the foveal square of that rectangle is processed and written back; the
    // rest of the eye keeps the pixels the application drew.
    bool process(const Region& region);

    // The eye's frustum in radians, as the application submitted it. Used to find the optical
    // centre for the foveal crop: a VR eye's frustum is not symmetric (the left eye reaches further
    // left than right), so the point that looks straight ahead is not the middle of the rectangle.
    // Call before the first process() of that eye. Zeroes restore the geometric centre.
    void set_frustum(float angle_left, float angle_right, float angle_up, float angle_down);

    // Pixels to push each eye's foveal square outward along its horizontal axis, away from the
    // other eye. 0 keeps it on the optical centre. Fixed for the session, from `nr_spread.txt`
    // beside the DLL (or XRFG_NR_SPREAD); read once, like the crop size.
    void set_crop_spread(std::uint32_t pixels);

    // Pixels to move the square up (+) or down (-) from the optical centre.
    void set_crop_rise(int pixels);

    // Debug: paint the foveal square this colour (1..7) instead of running the network. 0 is off.
    void set_debug_colour(std::uint32_t colour_index);

    bool ready() const noexcept;
    const std::string& last_error() const noexcept;
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Tells the layer where the network's DLL lives: its own folder. Kept out of the header's other
// declarations because it is a one-liner the caller can do itself.
std::wstring module_directory();

// Fixed foveation from XRFG_NR_FOVEA: the side of the centred square the network is built for,
// 0 when it runs on the whole eye. Read once; the layer passes it to EyeProcessor::ensure.
std::uint32_t configured_crop_width();

// How many times the network runs over each eye, from nr_layers.ini beside the DLL. 1 (the value
// when the file is absent) is every previous build's behaviour; 2 and 3 stack the network, each
// layer reading the picture the one before it produced.
std::uint32_t configured_layer_count();
const Settings::Layer& configured_layer(std::uint32_t index);

// Fixed foveation spread from nr_spread.txt / XRFG_NR_SPREAD: pixels to push each eye outward.
std::uint32_t configured_crop_spread();

// Vertical placement from nr_fovea.txt line 3: pixels up (+) or down (-).
int configured_crop_rise();

// Feather width in pixels from nr_fovea.txt line 4. 0 keeps a hard edge.
std::uint32_t configured_feather_pixels();

// Peripheral compression: 0 off, else the work percentage (SpatialWorkX/Y).
std::uint32_t configured_spatial_work();
std::uint32_t configured_spatial_centre();

// Percent added to the picture outside the crop. 0 leaves it alone.
int configured_outer_gain_percent();

// Debug paint from nr_debug.txt: a colour index 1..7 fills the foveal square with that colour
// instead of running the network. 0 runs normally.
std::uint32_t configured_debug_colour();

}  // namespace xrfg::nr

