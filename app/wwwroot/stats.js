// Formats the frame-rate readouts on both pages from WebRTC stats. No DOM access, so tests can import it.

// Returns the video entry of the given type ("inbound-rtp" or "outbound-rtp") from an RTCStatsReport.
export function findVideoStats(report, type) {
    if (!report) return null;
    return [...report.values()].find(entry => entry.type === type && entry.kind === "video") ?? null;
}

// Windows badge: what arrives from the iPhone and how many frames reached the camera in the last second.
// Returns null until the first frame has been decoded.
export function describeReceived(inbound, framesSent) {
    if (!inbound?.frameWidth) return null;
    return `${inbound.frameWidth}×${inbound.frameHeight} · ${Math.round(inbound.framesPerSecond ?? 0)} fps in · ${framesSent} fps out`;
}

// iPhone line: what the camera delivers (and its fastest mode) and what WebRTC sends, with any limit it reports.
export function describeSent(camera, fastest, outbound) {
    let text = `Camera ${camera.width}×${camera.height} · ${Math.round(camera.frameRate ?? 0)} fps`;
    if (fastest) text += ` (max ${Math.round(fastest)})`;
    if (outbound?.frameWidth) text += ` · sending ${outbound.frameWidth}×${outbound.frameHeight} · ${Math.round(outbound.framesPerSecond ?? 0)} fps`;
    const limit = outbound?.qualityLimitationReason;
    if (limit && limit !== "none") text += ` (limited by ${limit === "cpu" ? "iPhone CPU" : limit})`;
    return text;
}
