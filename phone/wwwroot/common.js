const key = location.hash.slice(1);

export const delay = ms => new Promise(resolve => setTimeout(resolve, ms));

export async function api(path, body) {
    const headers = { "X-OpenCam-Token": key };
    if (body instanceof Uint8Array) {
        headers["Content-Type"] = "application/octet-stream";
    } else if (body !== undefined) {
        headers["Content-Type"] = "application/json";
        body = JSON.stringify(body);
    }
    const response = await fetch(path, { method: body === undefined ? "GET" : "POST", headers, body });
    if (!response.ok) throw new Error(`OpenCam ${response.status}`);
    return response;
}

export async function gatherIce(peer, description) {
    await peer.setLocalDescription(description);
    for (let attempts = 0; attempts < 75 && peer.iceGatheringState !== "complete"; attempts++) {
        await delay(80);
    }
    return peer.localDescription.sdp;
}
