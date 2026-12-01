#pragma once

#include <windows.h>

namespace opencam
{
inline constexpr wchar_t cameraName[] = L"OpenCam";
inline constexpr wchar_t cameraClsidText[] = L"{A0DD165D-43A5-4A9B-934A-0E411FFB5555}";
inline constexpr GUID cameraClsid = {0xa0dd165d, 0x43a5, 0x4a9b, {0x93, 0x4a, 0x0e, 0x41, 0x1f, 0xfb, 0x55, 0x55}};
inline constexpr wchar_t sourceFileName[] = L"OpenCamSource.dll";
inline constexpr DWORD width = 640;
inline constexpr DWORD height = 360;
inline constexpr DWORD framesPerSecond = 30;
}

#define RETURN_IF_FAILED(expression)                       \
    do                                                     \
    {                                                      \
        const HRESULT operationResult = (expression);     \
        if (FAILED(operationResult)) return operationResult; \
    } while (false)
