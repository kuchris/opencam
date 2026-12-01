#pragma once

#include <windows.h>

// NV12 pixel helpers for the camera media source: a full-size luma plane followed by a
// half-size plane of interleaved U and V samples.
namespace opencam
{
inline DWORD Nv12Bytes(DWORD width, DWORD height) { return width * height * 3 / 2; }

// Moving colour bars shown while no phone frame is arriving. markerX moves a white block along the bottom.
void DrawTestFrame(BYTE* pixels, LONG stride, DWORD width, DWORD height, DWORD markerX);

// Copies a tightly packed NV12 phone frame into a sample buffer with the given stride,
// scaling it bilinearly when the sizes differ.
void CopyPhoneFrame(const BYTE* phone, DWORD phoneWidth, DWORD phoneHeight, BYTE* pixels, LONG stride,
    DWORD width, DWORD height);
}
