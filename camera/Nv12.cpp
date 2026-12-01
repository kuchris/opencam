#include "Nv12.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace opencam
{
namespace
{
// Bilinear scaling of one NV12 plane; channels is 1 for luma and 2 for the interleaved chroma plane.
void ScalePlane(const BYTE* source, DWORD sourceWidth, DWORD sourceHeight, BYTE* target, LONG targetStride,
    DWORD targetWidth, DWORD targetHeight, DWORD channels)
{
    struct Tap { DWORD first; DWORD second; DWORD weight; };
    auto taps = [](DWORD from, DWORD to) {
        std::vector<Tap> result(to);
        for (DWORD i = 0; i < to; ++i)
        {
            const double position = std::max(0.0, (i + 0.5) * from / to - 0.5);
            const DWORD first = std::min(static_cast<DWORD>(position), from - 1);
            result[i] = {first, std::min(first + 1, from - 1), static_cast<DWORD>((position - first) * 256)};
        }
        return result;
    };
    const auto columns = taps(sourceWidth, targetWidth);
    const auto rows = taps(sourceHeight, targetHeight);
    const DWORD sourceStride = sourceWidth * channels;
    for (DWORD y = 0; y < targetHeight; ++y)
    {
        const BYTE* top = source + sourceStride * rows[y].first;
        const BYTE* bottom = source + sourceStride * rows[y].second;
        const DWORD down = rows[y].weight;
        BYTE* out = target + targetStride * static_cast<LONG>(y);
        for (DWORD x = 0; x < targetWidth; ++x)
        {
            const Tap& column = columns[x];
            for (DWORD c = 0; c < channels; ++c)
            {
                const DWORD left = column.first * channels + c;
                const DWORD right = column.second * channels + c;
                const DWORD upper = top[left] * (256 - column.weight) + top[right] * column.weight;
                const DWORD lower = bottom[left] * (256 - column.weight) + bottom[right] * column.weight;
                out[x * channels + c] = static_cast<BYTE>((upper * (256 - down) + lower * down + 32768) >> 16);
            }
        }
    }
}
}

void DrawTestFrame(BYTE* pixels, LONG stride, DWORD width, DWORD height, DWORD markerX)
{
    struct Color { BYTE y; BYTE u; BYTE v; };
    constexpr std::array colors{
        Color{180, 128, 128}, Color{162, 44, 142}, Color{131, 156, 44}, Color{112, 72, 58},
        Color{84, 184, 198}, Color{65, 100, 212}, Color{35, 212, 114}, Color{24, 128, 128}
    };
    const DWORD bar = width / static_cast<DWORD>(colors.size());
    const DWORD markerHeight = height * 3 / 20;
    const DWORD markerWidth = width / 13;
    for (DWORD y = 0; y < height; ++y)
    {
        BYTE* row = pixels + stride * static_cast<LONG>(y);
        for (DWORD x = 0; x < width; ++x)
        {
            const bool marker = y >= height - markerHeight && x >= markerX && x < markerX + markerWidth;
            row[x] = marker ? 235 : colors[std::min<DWORD>(x / bar, 7)].y;
        }
    }
    for (DWORD y = 0; y < height / 2; ++y)
    {
        BYTE* row = pixels + stride * static_cast<LONG>(height + y);
        for (DWORD x = 0; x < width; x += 2)
        {
            const bool marker = y >= (height - markerHeight) / 2 && x >= markerX && x < markerX + markerWidth;
            const Color color = marker ? Color{235, 128, 128} : colors[std::min<DWORD>(x / bar, 7)];
            row[x] = color.u;
            row[x + 1] = color.v;
        }
    }
}

void CopyPhoneFrame(const BYTE* phone, DWORD phoneWidth, DWORD phoneHeight, BYTE* pixels, LONG stride,
    DWORD width, DWORD height)
{
    if (phoneWidth == width && phoneHeight == height)
    {
        for (DWORD row = 0; row < height * 3 / 2; ++row)
            std::memcpy(pixels + stride * static_cast<LONG>(row), phone + width * row, width);
        return;
    }
    ScalePlane(phone, phoneWidth, phoneHeight, pixels, stride, width, height, 1);
    ScalePlane(phone + phoneWidth * phoneHeight, phoneWidth / 2, phoneHeight / 2,
        pixels + stride * static_cast<LONG>(height), stride, width / 2, height / 2, 2);
}
}
