#pragma once

#include <windows.h>

#include <cstdio>
#include <cwchar>

namespace opencam
{
// Prints a failed step to stderr and passes the result through, for the camera host's console output.
inline HRESULT Report(const wchar_t* step, HRESULT result)
{
    if (FAILED(result)) std::fwprintf(stderr, L"%ls failed (0x%08lX).\n", step, static_cast<unsigned long>(result));
    return result;
}
}
