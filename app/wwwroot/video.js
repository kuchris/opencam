// Pure video helpers shared by the Windows and iPhone pages. No DOM access, so tests can import them.

// Converts RGBA pixels to NV12 (BT.601 limited range), averaging chroma over each 2×2 block.
export function toNv12(rgba, width, height) {
    const pixels = new Uint8Array(width * height * 3 / 2);
    for (let row = 0; row < height; row += 2) {
        for (let x = 0; x < width; x += 2) {
            let sumU = 0, sumV = 0;
            for (let dy = 0; dy < 2; dy++) {
                const first = (row + dy) * width + x;
                for (let dx = 0; dx < 2; dx++) {
                    const sample = first + dx;
                    const i = sample * 4;
                    const r = rgba[i], g = rgba[i + 1], b = rgba[i + 2];
                    pixels[sample] = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
                    sumU += -38 * r - 74 * g + 112 * b;
                    sumV += 112 * r - 94 * g - 18 * b;
                }
            }
            const c = width * height + (row / 2) * width + x;
            pixels[c] = ((sumU + 512) >> 10) + 128;
            pixels[c + 1] = ((sumV + 512) >> 10) + 128;
        }
    }
    return pixels;
}

// Converts planar I420 (Y, then U, then V) to NV12 (Y, then interleaved UV).
export function i420ToNv12(planar, width, height) {
    const lumaSize = width * height;
    const pixels = new Uint8Array(lumaSize * 3 / 2);
    pixels.set(planar.subarray(0, lumaSize));
    for (let i = 0, u = lumaSize, v = lumaSize * 5 / 4, quarter = lumaSize / 4; i < quarter; i++) {
        pixels[u + 2 * i] = planar[u + i];
        pixels[u + 2 * i + 1] = planar[v + i];
    }
    return pixels;
}

// Picks the size to send a frame to the Windows camera at. A frame already at a smaller size the camera
// accepts (for example 720p, which iOS uses to reach 60 fps) passes through unchanged and the camera scales it;
// anything else is scaled to the chosen output size here.
export function chooseFrameSize(incoming, output, acceptedSizes) {
    if (incoming && acceptedSizes.has(`${incoming.width}x${incoming.height}`) && incoming.width <= output.width) {
        return { width: incoming.width, height: incoming.height };
    }
    return { width: output.width, height: output.height };
}

// iOS keeps 1080p at 30 fps unless asked for more, even when the camera can do 60 (it reports "max 60").
// For 60 fps, try the chosen size, then each smaller size the Windows camera accepts (it scales them up),
// then any mode at that rate, and finally the chosen size at whatever rate iOS gives.
// `quality` comes from /phone/quality: { width, height, fps, frameSizes: [{ width, height }, ...] }.
export function cameraRequests(quality) {
    const sized = ({ width, height }) => ({ width: { ideal: width }, height: { ideal: height } });
    const fallback = { ...sized(quality), frameRate: { ideal: quality.fps, max: quality.fps } };
    if (quality.fps <= 30) return [fallback];
    const fast = { min: quality.fps, ideal: quality.fps };
    const smaller = (quality.frameSizes ?? [])
        .filter(size => size.width * size.height < quality.width * quality.height)
        .sort((a, b) => b.width * b.height - a.width * a.height);
    return [
        { ...sized(quality), frameRate: fast },
        ...smaller.map(size => ({ ...sized(size), frameRate: fast })),
        { frameRate: { exact: quality.fps } },
        fallback,
    ];
}

// Opens the first camera mode that really reaches the chosen frame rate, or the last one in the list.
export async function openCamera(getUserMedia, facing, quality) {
    const requests = cameraRequests(quality);
    for (const [index, request] of requests.entries()) {
        const last = index === requests.length - 1;
        let stream;
        try {
            stream = await getUserMedia({ audio: false, video: { facingMode: { ideal: facing }, ...request } });
        } catch (error) {
            if (last || error.name !== "OverconstrainedError") throw error;
            continue;
        }
        const rate = stream.getVideoTracks()[0]?.getSettings().frameRate ?? 0;
        if (last || rate >= quality.fps - 5) return stream;
        stream.getTracks().forEach(track => track.stop());
    }
}
