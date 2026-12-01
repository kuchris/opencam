import assert from "node:assert/strict";
import { describe, it } from "node:test";
import { describeReceived, describeSent, findVideoStats } from "../../app/wwwroot/stats.js";

describe("findVideoStats", () => {
    const report = new Map([
        ["a", { type: "inbound-rtp", kind: "audio" }],
        ["b", { type: "inbound-rtp", kind: "video", frameWidth: 1280 }],
        ["c", { type: "outbound-rtp", kind: "video", frameWidth: 1920 }],
    ]);

    it("finds the video entry of the requested type", () => {
        assert.equal(findVideoStats(report, "inbound-rtp").frameWidth, 1280);
        assert.equal(findVideoStats(report, "outbound-rtp").frameWidth, 1920);
    });

    it("returns null when there is no report or no match", () => {
        assert.equal(findVideoStats(null, "inbound-rtp"), null);
        assert.equal(findVideoStats(new Map(), "outbound-rtp"), null);
    });
});

describe("describeReceived", () => {
    it("shows the incoming size and both frame rates", () => {
        assert.equal(describeReceived({ frameWidth: 1280, frameHeight: 720, framesPerSecond: 59.6 }, 58),
            "1280×720 · 60 fps in · 58 fps out");
    });

    it("waits for the first decoded frame", () => {
        assert.equal(describeReceived(null, 0), null);
        assert.equal(describeReceived({ framesPerSecond: 30 }, 0), null);
    });

    it("treats a missing rate as zero", () => {
        assert.equal(describeReceived({ frameWidth: 1920, frameHeight: 1080 }, 3), "1920×1080 · 0 fps in · 3 fps out");
    });
});

describe("describeSent", () => {
    const camera = { width: 1920, height: 1080, frameRate: 30 };

    it("shows the camera's mode and its fastest rate", () => {
        assert.equal(describeSent(camera, 60, null), "Camera 1920×1080 · 30 fps (max 60)");
    });

    it("adds what WebRTC sends once it has stats", () => {
        const outbound = { frameWidth: 1280, frameHeight: 720, framesPerSecond: 59.8, qualityLimitationReason: "none" };
        assert.equal(describeSent({ width: 1280, height: 720, frameRate: 60 }, 60, outbound),
            "Camera 1280×720 · 60 fps (max 60) · sending 1280×720 · 60 fps");
    });

    it("names the limit when WebRTC is holding back", () => {
        const outbound = { frameWidth: 960, frameHeight: 540, framesPerSecond: 24 };
        assert.match(describeSent(camera, undefined, { ...outbound, qualityLimitationReason: "bandwidth" }), /\(limited by bandwidth\)$/);
        assert.match(describeSent(camera, undefined, { ...outbound, qualityLimitationReason: "cpu" }), /\(limited by iPhone CPU\)$/);
    });

    it("leaves out the fastest rate when the browser doesn't report it", () => {
        assert.equal(describeSent(camera, undefined, null), "Camera 1920×1080 · 30 fps");
    });
});
