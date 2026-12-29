// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Pure-Vulkan PC OpenXR backend wrapper (zero D3D12), for Windows and desktop Linux.
#include "vr/openxr_vulkan_win32.h"
#include <memory>

namespace mkw::vr {

class OpenXRWindowsBackend {
    std::unique_ptr<OpenXRWindowsVulkanBackend> backend_;
public:
    explicit OpenXRWindowsBackend(OpenXRLogCallback logger, bool /*vulkan*/ = true)
        : backend_(std::make_unique<OpenXRWindowsVulkanBackend>(logger)) {}
    bool QueryGraphicsRequirements(OpenXRRuntime& runtime) {
        return backend_->QueryGraphicsRequirements(runtime);
    }
    bool BindAurora(OpenXRRuntime& runtime) {
        return backend_->BindAurora(runtime);
    }
    void SetRenderScale(float scale) {
        backend_->SetRenderScale(scale);
    }
    OpenXRBeginStatus BeginFrame(const OpenXRPresentation& presentation, OpenXRBackendFrame& frame) {
        return backend_->BeginFrame(presentation, frame);
    }
    OpenXRSubmissionStatus WaitForSubmission(const OpenXRBackendFrame& frame, uint32_t timeout) {
        return backend_->WaitForSubmission(frame, timeout);
    }
    bool TryCancelPendingFrame(OpenXRBackendFrame& frame) {
        return backend_->TryCancelPendingFrame(frame);
    }
    bool RepeatFrame(const OpenXRBackendFrame& frame) {
        return backend_->RepeatFrame(frame);
    }
    bool FinishFrame(OpenXRBackendFrame& frame, bool submit) {
        return backend_->FinishFrame(frame, submit);
    }
    OpenXRBeginStatus PreparePacket(const OpenXRPresentation& presentation, OpenXRBackendFrame& frame) {
        return backend_->PreparePacket(presentation, frame);
    }
    bool TryCancelPendingPacket(OpenXRBackendFrame& frame) {
        return backend_->TryCancelPendingPacket(frame);
    }
    OpenXRBeginStatus BeginFrameForPacket(const OpenXRBackendFrame& packet, OpenXRBackendFrame& frame) {
        return backend_->BeginFrameForPacket(packet, frame);
    }
    OpenXRSubmissionStatus CopyRenderedEyes(const OpenXRBackendFrame& frame) {
        return backend_->CopyRenderedEyes(frame);
    }
    OpenXRBeginStatus KeepAliveCycle() {
        return backend_->KeepAliveCycle();
    }
    bool Shutdown() {
        return backend_->Shutdown();
    }
    bool PanelLayerAvailable() {
        return backend_->PanelLayerAvailable();
    }
    int64_t SwapchainFormat() {
        return backend_->SwapchainFormat();
    }
    const std::string& LastError() {
        return backend_->LastError();
    }
};

} // namespace mkw::vr
