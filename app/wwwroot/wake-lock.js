// Keeps the iPhone screen on while streaming (Screen Wake Lock, iOS 16.4+).
// iOS drops the lock when the page is hidden, so it is requested again when the page is shown.
export class ScreenWakeLock {
    #wanted = false;
    #lock = null;

    constructor() {
        document.addEventListener("visibilitychange", () => this.#request());
    }

    keep() {
        this.#wanted = true;
        this.#request();
    }

    release() {
        this.#wanted = false;
        this.#lock?.release().catch(() => {});
        this.#lock = null;
    }

    async #request() {
        if (!this.#wanted || this.#lock || !navigator.wakeLock || document.visibilityState !== "visible") return;
        try {
            this.#lock = await navigator.wakeLock.request("screen");
            this.#lock.addEventListener("release", () => { this.#lock = null; });
        } catch {
            this.#lock = null;
        }
    }
}
