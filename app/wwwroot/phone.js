import { api, delay, gatherIce } from "./common.js";

const main = document.querySelector("main");
const button = document.querySelector("#start");
const flip = document.querySelector("#flip");
const video = document.querySelector("#video");
const status = document.querySelector("#status");
const hint = document.querySelector("#hint");
const idleHint = hint.textContent;
let session;
let wakeLock = null;
// Video quality chosen in the OpenCam window on Windows.
let quality = { id: "1080p30", width: 1920, height: 1080, fps: 30, bitrate: 8_000_000 };

function show(state, message) {
    main.dataset.state = state;
    status.textContent = message;
}

async function keepAwake() {
    if (!session || wakeLock || !navigator.wakeLock || document.visibilityState !== "visible") return;
    try {
        wakeLock = await navigator.wakeLock.request("screen");
        wakeLock.addEventListener("release", () => { wakeLock = null; });
    } catch { wakeLock = null; }
}

function allowSleep() {
    wakeLock?.release().catch(() => {});
    wakeLock = null;
}

// iOS keeps 1080p at 30 fps unless asked for more, even when the camera can do 60 (it reports "max 60").
// For 60 fps, try camera modes from best to most likely, keep the first that really runs at 60,
// and fall back to the chosen resolution at whatever rate iOS gives.
function cameraRequests() {
    const size = { width: { ideal: quality.width }, height: { ideal: quality.height } };
    const fallback = { ...size, frameRate: { ideal: quality.fps, max: quality.fps } };
    if (quality.fps <= 30) return [fallback];
    const fast = { min: quality.fps, ideal: quality.fps };
    return [
        { ...size, frameRate: fast },
        { width: { ideal: 1280 }, height: { ideal: 720 }, frameRate: fast },
        { frameRate: { exact: quality.fps } },
        fallback,
    ];
}

async function openCamera() {
    const requests = cameraRequests();
    for (const [index, request] of requests.entries()) {
        const last = index === requests.length - 1;
        let stream;
        try {
            stream = await navigator.mediaDevices.getUserMedia({
                audio: false, video: { facingMode: { ideal: main.dataset.facing }, ...request },
            });
        } catch (error) {
            if (last || error.name !== "OverconstrainedError") throw error;
            continue;
        }
        const rate = stream.getVideoTracks()[0]?.getSettings().frameRate ?? 0;
        if (last || rate >= quality.fps - 5) return stream;
        stream.getTracks().forEach(track => track.stop());
    }
}

// Opens the camera again (after a quality change or a camera switch) and swaps it into the running stream.
async function reopenCamera(active) {
    active.stream.getVideoTracks().forEach(track => track.stop());
    const stream = await openCamera();
    if (session !== active) { stream.getTracks().forEach(track => track.stop()); return; }
    const track = stream.getVideoTracks()[0];
    await active.sender.replaceTrack(track);
    active.stream = stream;
    video.srcObject = stream;
    watchTrack(active, track);
}

async function loadQuality() {
    const next = await (await api("/phone/quality")).json();
    const changed = next.id !== quality.id;
    quality = next;
    return changed;
}

// The browser's default bitrate cap is far below what 1080p needs on a local network.
async function applyBitrate(active) {
    const parameters = active.sender.getParameters();
    if (!parameters.encodings?.length) return;
    parameters.encodings[0].maxBitrate = quality.bitrate;
    parameters.encodings[0].maxFramerate = quality.fps;
    await active.sender.setParameters(parameters).catch(() => {});
}

// Shows what the camera really delivers and what WebRTC sends, so a frame-rate limit is visible.
async function describeStream(active) {
    const track = active.stream.getVideoTracks()[0];
    const camera = track?.getSettings() ?? {};
    const fastest = track?.getCapabilities?.().frameRate?.max;
    const report = await active.peer.getStats().catch(() => null);
    const outbound = report && [...report.values()].find(entry => entry.type === "outbound-rtp" && entry.kind === "video");
    let text = `Camera ${camera.width}×${camera.height} · ${Math.round(camera.frameRate ?? 0)} fps`;
    if (fastest) text += ` (max ${Math.round(fastest)})`;
    if (outbound?.frameWidth) text += ` · sending ${outbound.frameWidth}×${outbound.frameHeight} · ${Math.round(outbound.framesPerSecond ?? 0)} fps`;
    const limit = outbound?.qualityLimitationReason;
    if (limit && limit !== "none") text += ` (limited by ${limit === "cpu" ? "iPhone CPU" : limit})`;
    if (session === active) hint.textContent = text;
}

async function followQuality(active) {
    while (session === active) {
        await delay(2000);
        if (session !== active) return;
        try {
            if (await loadQuality()) {
                await reopenCamera(active);
                await applyBitrate(active);
            }
            await describeStream(active);
        } catch { /* Keep streaming with the previous quality. */ }
    }
}

function stop(message = "Stopped", state = "idle") {
    const old = session;
    session = null;
    if (old) {
        old.peer.close();
        old.stream?.getTracks().forEach(track => track.stop());
        api(`/phone/stop/${old.id}`, {}).catch(() => {});
    }
    allowSleep();
    hint.textContent = idleHint;
    video.srcObject = null;
    show(state, message);
    button.textContent = "Start streaming";
    button.disabled = false;
}

function watchTrack(active, track) {
    track.addEventListener("ended", () => { if (session === active && active.stream.getVideoTracks()[0] === track) stop(); });
}

async function send() {
    const active = { id: crypto.randomUUID(), peer: new RTCPeerConnection({ iceServers: [] }) };
    session = active;
    show("starting", "Waiting for camera permission");
    button.disabled = true;
    try {
        await loadQuality().catch(() => {});
        active.stream = await openCamera();
        if (session !== active) { active.stream.getTracks().forEach(track => track.stop()); return; }
        video.srcObject = active.stream;
        const track = active.stream.getVideoTracks()[0];
        watchTrack(active, track);
        active.sender = active.peer.addTrack(track, active.stream);
        keepAwake();
        show("connecting", "Connecting to Windows…");
        button.textContent = "Stop streaming";
        button.disabled = false;
        active.peer.onconnectionstatechange = () => {
            if (session !== active) return;
            const state = active.peer.connectionState;
            if (state === "connected") {
                show("live", "Streaming");
                applyBitrate(active);
            }
            else if (state === "disconnected") show("connecting", "Reconnecting to Windows…");
            else if (state === "failed") stop("Connection lost. Check both devices are on the same local network.", "error");
        };
        const sdp = await gatherIce(active.peer, await active.peer.createOffer());
        if (session !== active) return;
        await api("/phone/offer", { id: active.id, sdp });
        for (let attempt = 0; attempt < 75 && session === active; attempt++) {
            const { answer } = await (await api(`/phone/answer/${active.id}`)).json();
            if (session !== active) return;
            if (answer) {
                await active.peer.setRemoteDescription({ type: "answer", sdp: answer.sdp });
                setTimeout(() => {
                    if (session === active && active.peer.connectionState !== "connected") stop("Can't reach Windows. Check the local network and try again.", "error");
                }, 16000);
                followQuality(active);
                return;
            }
            await delay(250);
        }
        if (session === active) stop("Windows didn't respond. Open OpenCam on the PC.", "error");
    } catch (error) {
        if (session === active) stop(error.name === "NotAllowedError" ? "Allow camera access for this browser on the iPhone." : "Couldn't start. Scan the pairing code on Windows again.", "error");
    }
}

async function switchCamera() {
    main.dataset.facing = main.dataset.facing === "user" ? "environment" : "user";
    const active = session;
    if (!active?.stream || !active.sender) return;
    flip.disabled = true;
    try {
        await reopenCamera(active);
    } catch {
        if (session === active) stop("Couldn't switch cameras. Tap Start streaming again.", "error");
    } finally {
        flip.disabled = false;
    }
}

button.addEventListener("click", () => session ? stop() : send());
flip.addEventListener("click", switchCamera);
document.addEventListener("visibilitychange", keepAwake);
window.addEventListener("pagehide", () => stop());
if (!navigator.mediaDevices?.getUserMedia || !location.hash) {
    button.disabled = true;
    flip.disabled = true;
    show("error", "Scan the OpenCam pairing code, then open it in Safari or Chrome.");
}
