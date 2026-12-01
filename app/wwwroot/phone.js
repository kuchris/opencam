// iPhone page: opens the camera at the quality chosen on Windows and streams it over WebRTC.
import { api, delay, gatherIce } from "./common.js";
import { describeSent, findVideoStats } from "./stats.js";
import { openCamera as openCameraMode } from "./video.js";
import { ScreenWakeLock } from "./wake-lock.js";

const main = document.querySelector("main");
const button = document.querySelector("#start");
const flip = document.querySelector("#flip");
const video = document.querySelector("#video");
const status = document.querySelector("#status");
const hint = document.querySelector("#hint");
const idleHint = hint.textContent;
const wakeLock = new ScreenWakeLock();

// The current streaming session: { id, peer, stream, sender }.
let session = null;
// Video quality chosen in the OpenCam window on Windows, from /phone/quality.
let quality = null;

function show(state, message) {
    main.dataset.state = state;
    status.textContent = message;
}

async function loadQuality() {
    const next = await (await api("/phone/quality")).json();
    const changed = next.id !== quality?.id;
    quality = next;
    return changed;
}

function openCamera() {
    return openCameraMode(constraints => navigator.mediaDevices.getUserMedia(constraints), main.dataset.facing, quality);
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

function watchTrack(active, track) {
    track.addEventListener("ended", () => { if (session === active && active.stream.getVideoTracks()[0] === track) stop(); });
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
    const outbound = findVideoStats(await active.peer.getStats().catch(() => null), "outbound-rtp");
    const text = describeSent(track?.getSettings() ?? {}, track?.getCapabilities?.().frameRate?.max, outbound);
    if (session === active) hint.textContent = text;
}

// Every 2 s: follow a quality change made on Windows, and refresh the readout.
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
    wakeLock.release();
    hint.textContent = idleHint;
    video.srcObject = null;
    show(state, message);
    button.textContent = "Start streaming";
    button.disabled = false;
}

// Waits up to about 19 s for Windows to answer the offer.
async function waitForAnswer(active) {
    for (let attempt = 0; attempt < 75 && session === active; attempt++) {
        const { answer } = await (await api(`/phone/answer/${active.id}`)).json();
        if (session !== active || answer) return answer;
        await delay(250);
    }
    return null;
}

async function send() {
    const active = { id: crypto.randomUUID(), peer: new RTCPeerConnection({ iceServers: [] }) };
    session = active;
    show("starting", "Waiting for camera permission");
    button.disabled = true;
    try {
        await loadQuality();
        active.stream = await openCamera();
        if (session !== active) { active.stream.getTracks().forEach(track => track.stop()); return; }
        video.srcObject = active.stream;
        const track = active.stream.getVideoTracks()[0];
        watchTrack(active, track);
        active.sender = active.peer.addTrack(track, active.stream);
        wakeLock.keep();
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
        const answer = await waitForAnswer(active);
        if (session !== active) return;
        if (!answer) {
            stop("Windows didn't respond. Open OpenCam on the PC.", "error");
            return;
        }
        await active.peer.setRemoteDescription({ type: "answer", sdp: answer.sdp });
        setTimeout(() => {
            if (session === active && active.peer.connectionState !== "connected") stop("Can't reach Windows. Check the local network and try again.", "error");
        }, 16000);
        followQuality(active);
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
window.addEventListener("pagehide", () => stop());
if (!navigator.mediaDevices?.getUserMedia || !location.hash) {
    button.disabled = true;
    flip.disabled = true;
    show("error", "Scan the OpenCam pairing code, then open it in Safari or Chrome.");
}
