#include "PhoneFrames.h"

namespace opencam
{
namespace
{
bool ReadExactly(HANDLE pipe, void* buffer, DWORD bytes)
{
    auto* cursor = static_cast<BYTE*>(buffer);
    while (bytes > 0)
    {
        DWORD received = 0;
        if (!ReadFile(pipe, cursor, bytes, &received, nullptr) || received == 0) return false;
        cursor += received;
        bytes -= received;
    }
    return true;
}
}

const BYTE* PhoneFrames::Read()
{
    const auto now = Clock::now();
    if (pipe_ == INVALID_HANDLE_VALUE && now >= retry_)
    {
        retry_ = now + std::chrono::seconds(1);
        pipe_ = CreateFileW(pipeName, GENERIC_READ, 0, nullptr, OPEN_EXISTING,
            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    }
    // Drain whatever is queued so the newest frame wins when the phone sends faster than the app reads.
    for (int i = 0; i < 4 && pipe_ != INVALID_HANDLE_VALUE; ++i)
    {
        FrameHeader header{};
        DWORD peeked = 0;
        DWORD pending = 0;
        if (!PeekNamedPipe(pipe_, &header, sizeof header, &peeked, &pending, nullptr))
        {
            Close();
            break;
        }
        if (peeked < sizeof header) break;
        if (header.magic != frameMagic || header.width < 2 || header.height < 2 || header.width > maxWidth ||
            header.height > maxHeight || header.width % 2 || header.height % 2)
        {
            Close();
            break;
        }
        const DWORD bytes = Nv12Bytes(header.width, header.height);
        if (pending < sizeof header + bytes) break;
        if (!ReadExactly(pipe_, &header, sizeof header) || !ReadExactly(pipe_, pixels_.data(), bytes))
        {
            Close();
            break;
        }
        width_ = header.width;
        height_ = header.height;
        lastFrame_ = now;
    }
    return now - lastFrame_ < std::chrono::seconds(1) ? pixels_.data() : nullptr;
}

void PhoneFrames::Close()
{
    if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
    pipe_ = INVALID_HANDLE_VALUE;
    lastFrame_ = {};
}
}
