import { api, delay, gatherIce } from "./common.js";

const button = document.querySelector("#start");
const video = document.querySelector("#video");
const status = document.querySelector("#status");
let session;

function stop(message = "已停止傳送") {
    const old = session;
    session = null;
    if (old) {
        old.peer.close();
        old.stream?.getTracks().forEach(track => track.stop());
        api(`/phone/stop/${old.id}`, {}).catch(() => {});
    }
    video.srcObject = null;
    status.textContent = message;
    button.textContent = "開始傳送";
    button.disabled = false;
}

async function send() {
    const active = { id: crypto.randomUUID(), peer: new RTCPeerConnection({ iceServers: [] }) };
    session = active;
    status.textContent = "等候相機權限";
    button.disabled = true;
    try {
        active.stream = await navigator.mediaDevices.getUserMedia({
            audio: false, video: { facingMode: { ideal: "user" }, width: { ideal: 640 }, height: { ideal: 360 }, frameRate: { ideal: 30, max: 30 } }
        });
        if (session !== active) { active.stream.getTracks().forEach(track => track.stop()); return; }
        video.srcObject = active.stream;
        const track = active.stream.getVideoTracks()[0];
        track.addEventListener("ended", () => { if (session === active) stop(); });
        active.peer.addTrack(track, active.stream);
        status.textContent = "連接 Windows…";
        button.textContent = "停止傳送";
        button.disabled = false;
        active.peer.onconnectionstatechange = () => {
            if (session !== active) return;
            const state = active.peer.connectionState;
            if (state === "connected") status.textContent = "傳送中";
            else if (state === "disconnected") status.textContent = "重新連接 Windows…";
            else if (state === "failed") stop("連線中斷。確認兩部機喺同一個區域網絡。");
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
                    if (session === active && active.peer.connectionState !== "connected") stop("連唔到 Windows。請檢查區域網絡再試。");
                }, 16000);
                return;
            }
            await delay(250);
        }
        if (session === active) stop("Windows 未回應。請打開電腦上嘅 OpenCam 配對頁。");
    } catch (error) {
        if (session === active) stop(error.name === "NotAllowedError" ? "請喺 iPhone 瀏覽器允許使用相機。" : "未能開始。請重新掃描 Windows 上嘅配對碼。");
    }
}

button.addEventListener("click", () => session ? stop() : send());
window.addEventListener("pagehide", () => stop());
if (!navigator.mediaDevices?.getUserMedia || !location.hash) {
    button.disabled = true;
    status.textContent = "請掃描 OpenCam 配對碼，再用 Safari 或 Chrome 開啟。";
}
