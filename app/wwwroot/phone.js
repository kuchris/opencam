import { api, delay, gatherIce } from "./common.js";

const main = document.querySelector("main");
const button = document.querySelector("#start");
const flip = document.querySelector("#flip");
const video = document.querySelector("#video");
const status = document.querySelector("#status");
let session;
let wakeLock = null;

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

function openCamera() {
    return navigator.mediaDevices.getUserMedia({
        audio: false,
        video: { facingMode: { ideal: main.dataset.facing }, width: { ideal: 640 }, height: { ideal: 360 }, frameRate: { ideal: 30, max: 30 } }
    });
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
            if (state === "connected") show("live", "Streaming");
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
        active.stream.getVideoTracks().forEach(track => track.stop());
        const stream = await openCamera();
        if (session !== active) { stream.getTracks().forEach(track => track.stop()); return; }
        const track = stream.getVideoTracks()[0];
        await active.sender.replaceTrack(track);
        active.stream = stream;
        video.srcObject = stream;
        watchTrack(active, track);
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
