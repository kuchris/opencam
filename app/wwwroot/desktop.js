import { api, delay, gatherIce } from "./common.js";

const main = document.querySelector("main");
const video = document.querySelector("#video");
const status = document.querySelector("#status");
const stats = document.querySelector("#stats");
const width = 640;
const height = 360;
let current;
let closed = false;

function show(state, message) {
    main.dataset.state = state;
    status.textContent = message;
}

async function downloadProfile() {
    const blob = await (await api("/desktop/profile")).blob();
    const link = document.createElement("a");
    link.href = URL.createObjectURL(blob);
    link.download = "OpenCam-Trust.mobileconfig";
    link.click();
    setTimeout(() => URL.revokeObjectURL(link.href), 1000);
}

function reset() {
    const old = current;
    current = null;
    old?.reader?.cancel().catch(() => {});
    old?.peer.close();
    video.srcObject = null;
    stats.textContent = "";
}

function toNv12(rgba) {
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

async function feedCamera(active, track) {
    const context = new OffscreenCanvas(width, height).getContext("2d", { willReadFrequently: true, alpha: false });
    const reader = new MediaStreamTrackProcessor({ track }).readable.getReader();
    active.reader = reader;
    let frames = 0, since = performance.now();
    try {
        while (current === active) {
            const { value: frame, done } = await reader.read();
            if (done) return;
            let pixels;
            try {
                const scale = Math.min(width / frame.displayWidth, height / frame.displayHeight);
                const w = Math.round(frame.displayWidth * scale), h = Math.round(frame.displayHeight * scale);
                context.fillRect(0, 0, width, height);
                context.drawImage(frame, (width - w) / 2, (height - h) / 2, w, h);
                pixels = toNv12(context.getImageData(0, 0, width, height).data);
            } finally { frame.close(); }
            if (current !== active) return;
            await api(`/desktop/frame/${active.id}`, pixels);
            if (main.dataset.state !== "live") show("live", "Receiving iPhone video");
            frames++;
            const now = performance.now();
            if (now - since >= 1000) {
                stats.textContent = `${width}×${height} · ${Math.round(frames * 1000 / (now - since))} fps`;
                frames = 0;
                since = now;
            }
        }
    } catch {
        if (current === active) show("error", "Video stopped. Start streaming again on the iPhone.");
    } finally { reader.releaseLock(); }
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

document.querySelector("#profile").addEventListener("click", () => downloadProfile().catch(() => show("error", "Couldn't download the certificate.")));
const copy = document.querySelector("#copy");
copy.addEventListener("click", async () => {
    try {
        await navigator.clipboard.writeText(document.querySelector("#camera-name").textContent);
        copy.textContent = "Copied";
    } catch {
        copy.textContent = "Couldn't copy";
    }
    setTimeout(() => { copy.textContent = "Copy"; }, 1500);
});
document.querySelector("#close").addEventListener("click", () => {
    closed = true;
    reset();
    api("/desktop/stop", {}).catch(() => {});
    show("idle", "OpenCam closed");
});

async function start() {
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
start().catch(() => { if (!closed) show("error", "OpenCam isn't running. Open it again on Windows."); });
