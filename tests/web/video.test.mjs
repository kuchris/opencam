// Run with: node --test "tests/web/*.test.mjs"
import assert from "node:assert/strict";
import { describe, it } from "node:test";
import { cameraRequests, chooseFrameSize, i420ToNv12, openCamera, toNv12 } from "../../app/wwwroot/video.js";

describe("chooseFrameSize", () => {
    const accepted = new Set(["1920x1080", "1280x720"]);
    const output1080 = { width: 1920, height: 1080 };

    it("passes a smaller accepted size through for the camera to scale", () => {
        assert.deepEqual(chooseFrameSize({ width: 1280, height: 720 }, output1080, accepted), { width: 1280, height: 720 });
    });

    it("keeps an incoming frame that already matches the output", () => {
        assert.deepEqual(chooseFrameSize({ width: 1920, height: 1080 }, output1080, accepted), output1080);
    });

    it("scales sizes the camera doesn't accept, such as portrait video", () => {
        assert.deepEqual(chooseFrameSize({ width: 1080, height: 1920 }, output1080, accepted), output1080);
        assert.deepEqual(chooseFrameSize({ width: 640, height: 480 }, output1080, accepted), output1080);
    });

    it("never sends more than the chosen output", () => {
        const output720 = { width: 1280, height: 720 };
        assert.deepEqual(chooseFrameSize({ width: 1920, height: 1080 }, output720, accepted), output720);
    });

    it("uses the output size when the frame has no size", () => {
        assert.deepEqual(chooseFrameSize(undefined, output1080, accepted), output1080);
    });
});

function solid(width, height, [r, g, b]) {
    const rgba = new Uint8Array(width * height * 4);
    for (let i = 0; i < rgba.length; i += 4) rgba.set([r, g, b, 255], i);
    return rgba;
}

describe("toNv12", () => {
    const cases = [
        ["white", [255, 255, 255], { y: 235, u: 128, v: 128 }],
        ["black", [0, 0, 0], { y: 16, u: 128, v: 128 }],
        ["red", [255, 0, 0], { y: 82, u: 90, v: 240 }],
        // The integer formula truncates, so pure green is 144 rather than the textbook 145.
        ["green", [0, 255, 0], { y: 144, u: 54, v: 34 }],
        ["blue", [0, 0, 255], { y: 41, u: 240, v: 110 }],
    ];
    for (const [name, rgb, expected] of cases) {
        it(`converts ${name} with BT.601 limited range`, () => {
            const pixels = toNv12(solid(4, 2, rgb), 4, 2);
            assert.equal(pixels.length, 4 * 2 * 3 / 2);
            assert.deepEqual([...pixels.subarray(0, 8)], Array(8).fill(expected.y));
            assert.deepEqual([...pixels.subarray(8)], [expected.u, expected.v, expected.u, expected.v]);
        });
    }

    it("averages chroma over each 2×2 block and keeps luma per pixel", () => {
        // Left column white, right column black, in a single 2×2 block.
        const rgba = new Uint8Array([255, 255, 255, 255, 0, 0, 0, 255, 255, 255, 255, 255, 0, 0, 0, 255]);
        const pixels = toNv12(rgba, 2, 2);
        assert.deepEqual([...pixels.subarray(0, 4)], [235, 16, 235, 16]);
        assert.deepEqual([...pixels.subarray(4)], [128, 128]);
    });
});

describe("i420ToNv12", () => {
    it("keeps luma and interleaves the U and V planes", () => {
        const width = 4, height = 2;
        const planar = new Uint8Array([
            1, 2, 3, 4, 5, 6, 7, 8, // Y
            10, 11,                 // U
            20, 21,                 // V
        ]);
        assert.deepEqual([...i420ToNv12(planar, width, height)], [1, 2, 3, 4, 5, 6, 7, 8, 10, 20, 11, 21]);
    });
});

// Shaped like the /phone/quality response.
const frameSizes = [{ width: 1920, height: 1080 }, { width: 1280, height: 720 }];
const quality30 = { width: 1920, height: 1080, fps: 30, frameSizes };
const quality60 = { width: 1920, height: 1080, fps: 60, frameSizes };

describe("cameraRequests", () => {
    it("asks once, capped at the frame rate, for 30 fps", () => {
        assert.deepEqual(cameraRequests(quality30), [
            { width: { ideal: 1920 }, height: { ideal: 1080 }, frameRate: { ideal: 30, max: 30 } },
        ]);
    });

    it("tries 1080p60, then 720p60, then any 60 fps mode, then falls back, for 60 fps", () => {
        const requests = cameraRequests(quality60);
        assert.equal(requests.length, 4);
        assert.deepEqual(requests[0], { width: { ideal: 1920 }, height: { ideal: 1080 }, frameRate: { min: 60, ideal: 60 } });
        assert.deepEqual(requests[1], { width: { ideal: 1280 }, height: { ideal: 720 }, frameRate: { min: 60, ideal: 60 } });
        assert.deepEqual(requests[2], { frameRate: { exact: 60 } });
        assert.deepEqual(requests[3], { width: { ideal: 1920 }, height: { ideal: 1080 }, frameRate: { ideal: 60, max: 60 } });
    });

    it("steps down through every smaller accepted size, largest first, and skips larger ones", () => {
        const sizes = [{ width: 640, height: 360 }, { width: 3840, height: 2160 }, { width: 1280, height: 720 }, { width: 1920, height: 1080 }];
        const widths = cameraRequests({ width: 1920, height: 1080, fps: 60, frameSizes: sizes })
            .filter(request => request.frameRate.min)
            .map(request => request.width.ideal);
        assert.deepEqual(widths, [1920, 1280, 640]);
    });

    it("has no smaller step when the server lists no frame sizes", () => {
        const requests = cameraRequests({ width: 1280, height: 720, fps: 60 });
        assert.equal(requests.length, 3);
        assert.deepEqual(requests.map(request => request.width?.ideal), [1280, undefined, 1280]);
    });
});

// A fake camera: each request gets the frame rate that `rateFor` returns, or throws its error.
function fakeCamera(rateFor) {
    const calls = [];
    const stopped = [];
    const getUserMedia = async constraints => {
        calls.push(constraints);
        const rate = rateFor(constraints.video);
        if (rate instanceof Error) throw rate;
        const track = { getSettings: () => ({ frameRate: rate }), stop: () => stopped.push(rate) };
        return { getVideoTracks: () => [track], getTracks: () => [track], rate };
    };
    return { getUserMedia, calls, stopped };
}

function overconstrained() {
    return Object.assign(new Error("overconstrained"), { name: "OverconstrainedError" });
}

describe("openCamera", () => {
    it("uses 1080p60 straight away when the camera offers it", async () => {
        const camera = fakeCamera(() => 60);
        const stream = await openCamera(camera.getUserMedia, "user", quality60);
        assert.equal(stream.rate, 60);
        assert.equal(camera.calls.length, 1);
        assert.deepEqual(camera.calls[0].video.facingMode, { ideal: "user" });
        assert.equal(camera.calls[0].audio, false);
    });

    it("drops to 720p60 when iOS keeps 1080p at 30, and stops the rejected stream", async () => {
        const camera = fakeCamera(video => (video.width?.ideal === 1280 ? 60 : 30));
        const stream = await openCamera(camera.getUserMedia, "environment", quality60);
        assert.equal(stream.rate, 60);
        assert.equal(camera.calls.length, 2);
        assert.deepEqual(camera.stopped, [30]);
    });

    it("accepts a little under the target rate", async () => {
        const camera = fakeCamera(() => 56);
        assert.equal((await openCamera(camera.getUserMedia, "user", quality60)).rate, 56);
        assert.equal(camera.calls.length, 1);
    });

    it("falls back to 30 fps when no mode reaches 60", async () => {
        const camera = fakeCamera(video => (video.frameRate.exact ? overconstrained() : 30));
        const stream = await openCamera(camera.getUserMedia, "user", quality60);
        assert.equal(stream.rate, 30);
        assert.equal(camera.calls.length, 4);
        assert.deepEqual(camera.calls[3].video.frameRate, { ideal: 60, max: 60 });
    });

    it("skips modes the camera refuses", async () => {
        const camera = fakeCamera(video => (video.frameRate.min ? overconstrained() : 60));
        const stream = await openCamera(camera.getUserMedia, "user", quality60);
        assert.equal(stream.rate, 60);
        assert.deepEqual(camera.calls[2].video.frameRate, { exact: 60 });
    });

    it("reports a denied camera instead of trying other modes", async () => {
        const denied = Object.assign(new Error("denied"), { name: "NotAllowedError" });
        const camera = fakeCamera(() => denied);
        await assert.rejects(openCamera(camera.getUserMedia, "user", quality60), { name: "NotAllowedError" });
        assert.equal(camera.calls.length, 1);
    });

    it("asks only once for 30 fps", async () => {
        const camera = fakeCamera(() => 30);
        assert.equal((await openCamera(camera.getUserMedia, "user", quality30)).rate, 30);
        assert.equal(camera.calls.length, 1);
    });
});
