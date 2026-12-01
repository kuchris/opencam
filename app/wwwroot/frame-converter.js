// Turns decoded WebRTC video frames into NV12 for the Windows camera.
import { chooseFrameSize, i420ToNv12, toNv12 } from "./video.js";

export class FrameConverter {
    #acceptedSizes;
    #context = null;
    #copyWorks = true;

    // acceptedSizes: a Set of "WIDTHxHEIGHT" strings the camera accepts.
    constructor(acceptedSizes) {
        this.#acceptedSizes = acceptedSizes;
    }

    // Returns { pixels, width, height } for a frame, given the chosen output size. Does not close the frame.
    async convert(frame, output) {
        const { width, height } = chooseFrameSize(frame.visibleRect, output, this.#acceptedSizes);
        let pixels = null;
        if (this.#copyWorks) pixels = await this.#copyYuv(frame, width, height).catch(() => { this.#copyWorks = false; return null; });
        return { pixels: pixels ?? this.#drawAndConvert(frame, width, height), width, height };
    }

    // Decoded frames are usually YUV already. When the size matches, copy them out directly,
    // which takes about 1 ms instead of about 10 ms for the canvas readback and colour conversion.
    async #copyYuv(frame, width, height) {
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
            return i420ToNv12(planar, width, height);
        }
        return null;
    }

    // Fallback: letterbox the frame into the output size on a canvas and convert RGB to NV12.
    #drawAndConvert(frame, width, height) {
        if (this.#context?.canvas.width !== width || this.#context?.canvas.height !== height) {
            this.#context = new OffscreenCanvas(width, height).getContext("2d", { willReadFrequently: true, alpha: false });
        }
        const context = this.#context;
        const scale = Math.min(width / frame.displayWidth, height / frame.displayHeight);
        const w = Math.round(frame.displayWidth * scale), h = Math.round(frame.displayHeight * scale);
        context.fillRect(0, 0, width, height);
        context.drawImage(frame, (width - w) / 2, (height - h) / 2, w, h);
        return toNv12(context.getImageData(0, 0, width, height).data, width, height);
    }
}
