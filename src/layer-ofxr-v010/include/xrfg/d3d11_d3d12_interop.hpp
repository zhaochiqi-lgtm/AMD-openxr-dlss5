#pragma once

#include <d3d11_4.h>
#include <d3d12.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>

namespace xrfg {

enum class D3D11InteropInitializationStage : std::uint32_t {
    complete = 0,
    arguments = 1,
    context_device = 2,
    adapter_luid = 3,
    source_description = 4,
    source_validation = 5,
    current_validation = 6,
    synthetic_validation = 7,
    device5 = 8,
    context4 = 9,
    source_create_d3d12 = 10,
    source_create_handle = 11,
    source_device1 = 12,
    source_open_d3d11 = 13,
    current_create_d3d12 = 14,
    current_create_handle = 15,
    current_device1 = 16,
    current_open_d3d11 = 17,
    synthetic_create_d3d12 = 18,
    synthetic_create_handle = 19,
    synthetic_device1 = 20,
    synthetic_open_d3d11 = 21,
    create_fence = 22,
    create_fence_handle = 23,
    open_d3d11_fence = 24,
    create_event = 25,
    create_transition_allocator = 26,
    create_transition_list = 27,
};

// Creates a private D3D12 device and direct queue on the adapter that owns the
// supplied D3D11 OpenXR device. The caller retains both returned objects.
[[nodiscard]] HRESULT create_d3d12_device_for_d3d11(
    ID3D11Device* d3d11_device,
    ID3D12Device** d3d12_device,
    ID3D12CommandQueue** d3d12_queue) noexcept;

// Same, but the pair is kept for the life of the process and handed out again for
// every later D3D11 OpenXR device on the same adapter. A host that throws its first
// session away and builds a second one from the game's texture - OpenComposite does
// exactly that when it learns which graphics API the game uses - would otherwise get
// a new D3D12 queue, and neural rendering, whose command lists and fence follow one
// queue, would decline every frame of the second session. The returned objects are
// AddRef'd for the caller.
[[nodiscard]] HRESULT acquire_shared_d3d12_device_for_d3d11(
    ID3D11Device* d3d11_device,
    ID3D12Device** d3d12_device,
    ID3D12CommandQueue** d3d12_queue) noexcept;

// Owns the same-adapter resources and shared timeline fence used to move the
// released mip-zero OpenXR image from D3D11 into the existing D3D12 history and
// to publish current/synthetic D3D12 output back into private D3D11 OpenXR
// swapchains. Every transfer is GPU ordered; per-frame calls do not CPU-wait.
class D3D11D3D12SwapchainInterop final {
public:
    D3D11D3D12SwapchainInterop() noexcept;
    ~D3D11D3D12SwapchainInterop();

    D3D11D3D12SwapchainInterop(const D3D11D3D12SwapchainInterop&) = delete;
    D3D11D3D12SwapchainInterop& operator=(
        const D3D11D3D12SwapchainInterop&) = delete;

    // `current_destination_images` and `synthetic_destination_images` may be empty: that is the
    // neural-rendering-only bridge, where the released image is carried to D3D12, processed there and
    // copied straight back into the same D3D11 image (publish_source) instead of into private
    // swapchains the layer owns. A frame-generation bridge passes all three.
    [[nodiscard]] HRESULT initialize(
        ID3D11Device* d3d11_device,
        ID3D11DeviceContext* d3d11_context,
        ID3D12Device* d3d12_device,
        ID3D12CommandQueue* d3d12_queue,
        std::span<ID3D11Texture2D* const> source_images,
        std::span<ID3D11Texture2D* const> current_destination_images,
        std::span<ID3D11Texture2D* const> synthetic_destination_images,
        D3D11InteropInitializationStage* failure_stage = nullptr) noexcept;

    [[nodiscard]] std::span<ID3D12Resource* const> source_images() const noexcept;
    [[nodiscard]] std::span<ID3D12Resource* const>
    current_destination_images() const noexcept;
    [[nodiscard]] std::span<ID3D12Resource* const>
    synthetic_destination_images() const noexcept;

    // Must be called while the application still owns the released source
    // image. Queues D3D11 mip-zero copies and makes the D3D12 queue wait for
    // them before any history access.
    [[nodiscard]] HRESULT prepare_capture(std::uint32_t source_index) noexcept;

    // Marks the shared source safe for the next D3D11 write after the history
    // copy submitted immediately before this call completes on the D3D12 queue.
    [[nodiscard]] HRESULT finish_capture() noexcept;

    // Makes the D3D12 queue wait for any earlier D3D11 publication copy before
    // the synthesizer can reuse a shared destination.
    [[nodiscard]] HRESULT prepare_synthesis() noexcept;

    // Neural rendering on the released image, D3D11 game or not: the network runs on the shared
    // D3D12 copy of the application's texture (source_images()), which the DLL treats as a render
    // target, while D3D11 may only touch that copy in COMMON. These two bracket the network with the
    // transitions it expects; both are pure queue work on the D3D12 queue the network itself uses,
    // so the order is the queue's and nothing waits on the CPU.
    [[nodiscard]] HRESULT begin_neural_source(std::uint32_t source_index) noexcept;
    [[nodiscard]] HRESULT end_neural_source(std::uint32_t source_index) noexcept;

    // Copies the shared D3D12 copy - processed in place by the network - back into the application's
    // own D3D11 texture. The D3D12 queue signals after the network's submission and the D3D11
    // context waits on the same shared fence, so the copy is ordered behind the network without a
    // CPU wait, and the application's next frame is ordered behind the copy on its own context.
    [[nodiscard]] HRESULT publish_source(std::uint32_t source_index) noexcept;

    // Called immediately after the synthesizer submission on the same D3D12
    // queue. Queues a D3D11 wait and mip-zero copies into the acquired private
    // OpenXR images.
    [[nodiscard]] HRESULT publish(
        std::uint32_t current_destination_index,
        std::optional<std::uint32_t> synthetic_destination_index) noexcept;

    [[nodiscard]] HRESULT wait_for_idle() noexcept;
    [[nodiscard]] bool initialized() const noexcept;

private:
    struct Impl;

    mutable std::mutex mutex_;
    std::unique_ptr<Impl> impl_;
};

}  // namespace xrfg
