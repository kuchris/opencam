#pragma once

#include <windows.h>

namespace opencam
{
inline constexpr wchar_t cameraName[] = L"OpenCam";
inline constexpr wchar_t cameraClsidText[] = L"{A0DD165D-43A5-4A9B-934A-0E411FFB5555}";
inline constexpr GUID cameraClsid = {0xa0dd165d, 0x43a5, 0x4a9b, {0x93, 0x4a, 0x0e, 0x41, 0x1f, 0xfb, 0x55, 0x55}};
inline constexpr wchar_t sourceFileName[] = L"OpenCamSource.dll";

// Formats the Windows camera offers. Each app picks one; the first is the default.
struct VideoFormat
{
    DWORD width;
    DWORD height;
    DWORD framesPerSecond;
};
inline constexpr VideoFormat videoFormats[] = {
    {1920, 1080, 30}, {1920, 1080, 60}, {1280, 720, 30}, {1280, 720, 60}, {640, 360, 30},
};
inline constexpr DWORD maxWidth = 1920;
inline constexpr DWORD maxHeight = 1080;

// OpenCam.exe sends each phone frame through the pipe as this header followed by NV12 pixels.
struct FrameHeader
{
    DWORD magic;
    WORD width;
    WORD height;
};
inline constexpr DWORD frameMagic = 0x3231564E; // "NV12"
inline constexpr wchar_t pipeName[] = L"\\\\.\\pipe\\OpenCam.Video.A0DD165D-43A5-4A9B-934A-0E411FFB5555";
}

#define RETURN_IF_FAILED(expression)                       \
    do                                                     \
    {                                                      \
        const HRESULT operationResult = (expression);     \
        if (FAILED(operationResult)) return operationResult; \
    } while (false)
