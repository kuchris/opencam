import { api, delay, gatherIce } from "./common.js";

const main = document.querySelector("main");
const video = document.querySelector("#video");
const status = document.querySelector("#status");
const stats = document.querySelector("#stats");
const qualityPicker = document.querySelector("#quality");
// Frame size sent to the Windows camera; follows the Video quality setting.
let output = { width: 1920, height: 1080 };
// Frame sizes the Windows camera accepts; it scales them to whatever format the meeting app picked.
const cameraSizes = new Set(["1280x720", "1920x1080"]);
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

function toNv12(rgba, width, height) {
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

// Decoded WebRTC frames are usually YUV already. When the size matches, copy them out directly,
// which takes about 1 ms instead of about 10 ms for the canvas readback and colour conversion.
async function copyYuv(frame, width, height) {
    if (frame.visibleRect?.width !== width || frame.visibleRect?.height !== height) return null;
    const lumaSize = width * height;
    if (frame.format === "NV12") {
        const pixels = new Uint8Array(lumaSize * 3 / 2);
        await frame.copyTo(pixels, { layout: [{ offset: 0, stride: width }, { offset: lumaSize, stride: width }] });
        return pixels;
    }
    if (frame.format === "I420") {
        const planar = new Uint8Array(lumaSize * 3 / 2);
        await frame.copyTo(planar, { layout: [
            { offset: 0, stride: width }, { offset: lumaSize, stride: width / 2 }, { offset: lumaSize * 5 / 4, stride: width / 2 },
        ] });
        const pixels = new Uint8Array(lumaSize * 3 / 2);
        pixels.set(planar.subarray(0, lumaSize));
        for (let i = 0, u = lumaSize, v = lumaSize * 5 / 4, quarter = lumaSize / 4; i < quarter; i++) {
            pixels[u + 2 * i] = planar[u + i];
            pixels[u + 2 * i + 1] = planar[v + i];
        }
        return pixels;
    }
    return null;
}

async function feedCamera(active, track) {
    let context = null;
    let fastPath = true;
    const reader = new MediaStreamTrackProcessor({ track }).readable.getReader();
    active.reader = reader;
    active.sent = 0;
    // One upload stays in flight while the next frame is prepared.
    let upload = Promise.resolve();
    try {
        while (current === active) {
            const { value: frame, done } = await reader.read();
            if (done) return;
            let { width, height } = output;
            // When the iPhone sends a smaller size the camera accepts (for example 720p to reach 60 fps),
            // pass it through unchanged and let the camera scale it, instead of upscaling here.
            const incoming = frame.visibleRect;
            if (incoming && cameraSizes.has(`${incoming.width}x${incoming.height}`) && incoming.width <= width) {
                ({ width, height } = incoming);
            }
            let pixels = null;
            try {
                if (fastPath) pixels = await copyYuv(frame, width, height).catch(() => { fastPath = false; return null; });
                if (!pixels) {
                    if (context?.canvas.width !== width || context?.canvas.height !== height) {
                        context = new OffscreenCanvas(width, height).getContext("2d", { willReadFrequently: true, alpha: false });
                    }
                    const scale = Math.min(width / frame.displayWidth, height / frame.displayHeight);
                    const w = Math.round(frame.displayWidth * scale), h = Math.round(frame.displayHeight * scale);
                    context.fillRect(0, 0, width, height);
                    context.drawImage(frame, (width - w) / 2, (height - h) / 2, w, h);
                    pixels = toNv12(context.getImageData(0, 0, width, height).data, width, height);
                }
            } finally { frame.close(); }
            if (current !== active) return;
            await upload;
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

// Shows what arrives from the iPhone and what reaches the Windows camera, once a second.
async function reportRates(active) {
    let sent = 0;
    while (current === active) {
        await delay(1000);
        if (current !== active) return;
        const report = await active.peer.getStats().catch(() => null);
        const inbound = report && [...report.values()].find(entry => entry.type === "inbound-rtp" && entry.kind === "video");
        const out = active.sent - sent;
        sent = active.sent;
        if (!inbound?.frameWidth) continue;
        stats.textContent = `${inbound.frameWidth}×${inbound.frameHeight} · ${Math.round(inbound.framesPerSecond ?? 0)} fps in · ${out} fps out`;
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

async function loadQuality() {
    const { current: chosen, options } = await (await api("/desktop/quality")).json();
    for (const option of options) cameraSizes.add(`${option.width}x${option.height}`);
    const buttons = options.map(option => {
        const button = document.createElement("button");
        button.type = "button";
        button.setAttribute("role", "radio");
        const [resolution, rate] = option.label.split(" · ");
        button.append(resolution, Object.assign(document.createElement("small"), { textContent: rate }));
        button.addEventListener("click", () => choose(option));
        qualityPicker.append(button);
        return { option, button };
    });
    function mark(option) {
        output = { width: option.width, height: option.height };
        for (const entry of buttons) entry.button.setAttribute("aria-checked", String(entry.option === option));
    }
    async function choose(option) {
        const previous = buttons.find(entry => entry.button.getAttribute("aria-checked") === "true")?.option;
        mark(option);
        try { await api("/desktop/quality", { id: option.id }); }
        catch { if (previous) mark(previous); }
    }
    mark(options.find(option => option.id === chosen) ?? options[0]);
}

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
start().catch(() => { if (!closed) show("error", "OpenCam isn't running. Open it again on Windows."); });
