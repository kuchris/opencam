#pragma once

#include "Camera.h"
#include "Nv12.h"

#include <chrono>
#include <vector>

namespace opencam
{
// Reads the newest phone frame that OpenCam.exe sends through the local pipe (see FrameHeader).
class PhoneFrames
{
public:
    ~PhoneFrames() { Close(); }

    // Returns the newest frame's NV12 pixels, or nullptr when no frame arrived in the last second.
    // Connects to the pipe on first use and retries once a second after a failure.
    const BYTE* Read();

    DWORD Width() const { return width_; }
    DWORD Height() const { return height_; }

    void Close();

private:
    using Clock = std::chrono::steady_clock;

    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    Clock::time_point retry_{};
    Clock::time_point lastFrame_{};
    DWORD width_ = 0;
    DWORD height_ = 0;
    std::vector<BYTE> pixels_ = std::vector<BYTE>(Nv12Bytes(maxWidth, maxHeight));
};
}
