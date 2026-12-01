// The Video quality buttons in the OpenCam window.

// Fills `container` with one radio button per option ({ id, label, width, height } from /desktop/quality)
// and marks `currentId`. Calls onSelect(option) for the initial choice and whenever it changes.
// save(option) stores a new choice; if it fails, the previous choice is restored.
export function showQualityPicker(container, options, currentId, { onSelect, save }) {
    const entries = options.map(option => {
        const button = document.createElement("button");
        button.type = "button";
        button.setAttribute("role", "radio");
        const [resolution, rate] = option.label.split(" · ");
        button.append(resolution, Object.assign(document.createElement("small"), { textContent: rate }));
        button.addEventListener("click", () => choose(option));
        container.append(button);
        return { option, button };
    });

    function select(option) {
        for (const entry of entries) entry.button.setAttribute("aria-checked", String(entry.option === option));
        onSelect(option);
    }

    async function choose(option) {
        const previous = entries.find(entry => entry.button.getAttribute("aria-checked") === "true")?.option;
        select(option);
        try { await save(option); }
        catch { if (previous) select(previous); }
    }

    select(options.find(option => option.id === currentId) ?? options[0]);
}
