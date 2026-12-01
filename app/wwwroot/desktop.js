// Windows page in the OpenCam window: shows the pairing code, answers the iPhone's WebRTC offer,
// and uploads each received frame to the Windows camera.
import { api, delay, gatherIce } from "./common.js";
import { FrameConverter } from "./frame-converter.js";
import { showQualityPicker } from "./quality-picker.js";
import { describeReceived, findVideoStats } from "./stats.js";

const main = document.querySelector("main");
const video = document.querySelector("#video");
const status = document.querySelector("#status");
const stats = document.querySelector("#stats");

// Frame size sent to the Windows camera. It and the accepted sizes come from /desktop/quality.
let output = null;
const acceptedSizes = new Set();
// The current iPhone session: { id, peer, reader, sent }.
let current = null;
let closed = false;

function show(state, message) {
    main.dataset.state = state;
    status.textContent = message;
}

function reset() {
    const old = current;
    current = null;
    old?.reader?.cancel().catch(() => {});
    old?.peer.close();
    video.srcObject = null;
    stats.textContent = "";
}

// Converts each received frame and uploads it, keeping one upload in flight while the next is prepared.
async function feedCamera(active, track) {
    const converter = new FrameConverter(acceptedSizes);
    const reader = new MediaStreamTrackProcessor({ track }).readable.getReader();
    active.reader = reader;
    active.sent = 0;
    let upload = Promise.resolve();
    try {
        while (current === active) {
            const { value: frame, done } = await reader.read();
            if (done) return;
            let converted;
            try { converted = await converter.convert(frame, output); }
            finally { frame.close(); }
            if (current !== active) return;
            await upload;
            const { pixels, width, height } = converted;
            upload = api(`/desktop/frame/${active.id}?w=${width}&h=${height}`, pixels).then(() => {
                active.sent++;
                if (current === active && main.dataset.state !== "live") show("live", "Receiving iPhone video");
            });
        }
    } catch {
        if (current === active) show("error", "Video stopped. Start streaming again on the iPhone.");
    } finally {
        reader.releaseLock();
        upload.catch(() => {});
    }
}

// Updates the badge once a second with what arrives from the iPhone and what reaches the camera.
async function reportRates(active) {
    let sent = 0;
    while (current === active) {
        await delay(1000);
        if (current !== active) return;
        const inbound = findVideoStats(await active.peer.getStats().catch(() => null), "inbound-rtp");
        const text = describeReceived(inbound, active.sent - sent);
        sent = active.sent;
        if (text) stats.textContent = text;
    }
}

async function accept(offer) {
    reset();
    if (!globalThis.MediaStreamTrackProcessor) {
        show("error", "Can't process video. Update the Microsoft Edge WebView2 Runtime.");
        return;
    }
    const active = { id: offer.id, peer: new RTCPeerConnection({ iceServers: [] }) };
    current = active;
    try {
        active.peer.ontrack = event => {
            video.srcObject = new MediaStream([event.track]);
            feedCamera(active, event.track);
            reportRates(active);
        };
        show("connecting", "Connecting to iPhone…");
        await active.peer.setRemoteDescription({ type: "offer", sdp: offer.sdp });
        const sdp = await gatherIce(active.peer, await active.peer.createAnswer());
        await api("/desktop/answer", { id: offer.id, sdp });
        active.peer.onconnectionstatechange = () => {
            if (current === active && ["failed", "disconnected"].includes(active.peer.connectionState)) show("connecting", "Waiting for iPhone to reconnect");
        };
    } catch {
        if (current === active) show("error", "Connection failed. Start streaming again on the iPhone.");
    }
}

async function downloadProfile() {
    const blob = await (await api("/desktop/profile")).blob();
    const link = document.createElement("a");
    link.href = URL.createObjectURL(blob);
    link.download = "OpenCam-Trust.mobileconfig";
    link.click();
    setTimeout(() => URL.revokeObjectURL(link.href), 1000);
}

async function copyCameraName(button) {
    try {
        await navigator.clipboard.writeText(document.querySelector("#camera-name").textContent);
        button.textContent = "Copied";
    } catch {
        button.textContent = "Couldn't copy";
    }
    setTimeout(() => { button.textContent = "Copy"; }, 1500);
}

async function loadQuality() {
    const { current: chosen, options, frameSizes } = await (await api("/desktop/quality")).json();
    for (const size of frameSizes) acceptedSizes.add(`${size.width}x${size.height}`);
    showQualityPicker(document.querySelector("#quality"), options, chosen, {
        onSelect: option => { output = { width: option.width, height: option.height }; },
        save: option => api("/desktop/quality", { id: option.id }),
    });
}

// Polls for the iPhone's offer and accepts each new one until OpenCam closes.
async function start() {
    await loadQuality();
    const image = document.querySelector("#qr");
    image.src = URL.createObjectURL(await (await api("/desktop/qr")).blob());
    image.hidden = false;
    let lastOffer = null;
    while (!closed) {
        const { offer } = await (await api("/desktop/offer")).json();
        if (offer?.id && offer.id !== lastOffer) await accept(offer);
        if (!offer && lastOffer) {
            reset();
            show("waiting", "Waiting for iPhone");
        }
        lastOffer = offer?.id ?? null;
        await delay(300);
    }
}

document.querySelector("#profile").addEventListener("click", () => downloadProfile().catch(() => show("error", "Couldn't download the certificate.")));
document.querySelector("#copy").addEventListener("click", event => copyCameraName(event.currentTarget));
document.querySelector("#close").addEventListener("click", () => {
    closed = true;
    reset();
    api("/desktop/stop", {}).catch(() => {});
    show("idle", "OpenCam closed");
});
start().catch(() => { if (!closed) show("error", "OpenCam isn't running. Open it again on Windows."); });
