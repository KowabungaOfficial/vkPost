// The before/after comparison and the install tabs. The pictures are made by tools/make-images.sh.
(function () {
    "use strict";

    const comparisons = [
        {
            id: "sharpen",
            name: "Sharpening",
            text: "A picture softened the way a game's own TAA softens it, sharpened with Contrast Adaptive Sharpening: the letters, the mortar between the bricks and the joints of the tiles come back, without bright halos around them.",
            config: "effects = cas\ncasSharpness = 0.6\ncasAntiHalo = 0.5",
        },
        {
            id: "antialiasing",
            name: "Anti-aliasing",
            text: "The jagged edges of the buildings, the wires and the grid smoothed by SMAA. Shown at twice the size, so that the steps of the edges are easy to see.",
            config: "effects = smaa",
            pixels: true,
        },
        {
            id: "deband",
            name: "Debanding",
            text: "A sky stored with too few shades shows bands; debanding blends them into a smooth gradient and leaves the edges of the hills alone.",
            config: "effects = deband",
        },
        {
            id: "vivid",
            name: "Color",
            text: "Livelier colors from vibrance, which raises the dull colors more than the ones that are already strong, and a little more contrast.",
            config: "effects = color\ncolorVibrance = 0.35\ncolorContrast = 1.05",
        },
        {
            id: "cinematic",
            name: "Film look",
            text: "Warmer and a little less saturated, with more contrast, a vignette at the edges and film grain.",
            config: "effects = color:vignette:grain\ncolorTemperature = 0.12\ncolorSaturation = 0.92\ncolorContrast = 1.08\nvignetteStrength = 0.35\ngrainIntensity = 0.12",
        },
        {
            id: "colorblind",
            name: "Colorblind filters",
            text: "The colors moved so that red and green stay apart for people with deuteranopia. The same filter can also simulate it, to check a picture.",
            config: "effects = colorblind\ncolorblindType = deuteranopia\ncolorblindMode = correct",
        },
        {
            id: "crt",
            name: "CRT shaders",
            text: "CRT-Royale, a ReShade shader, on a pixel art game: the scanlines, the phosphor mask and the glow of a tube television.",
            config: "effects = crtroyale\ncrtroyale = crt-royale.fx",
            pixels: true,
        },
        {
            id: "upscale",
            name: "Upscaling",
            text: "The game renders at half the window's size, for more frames. Stretched to the window it is blurry; FSR 1 upscales it with sharper edges and text.",
            config: "upscale = fsr\nrenderScale = 0.5",
            before: "Stretched",
            after: "FSR 1",
        },
    ];

    const frame = document.getElementById("frame");
    const before = document.getElementById("before");
    const after = document.getElementById("after");
    const range = document.getElementById("range");
    const picker = document.getElementById("picker");
    const title = document.getElementById("compare-title");
    const text = document.getElementById("compare-text");
    const config = document.getElementById("compare-config");
    const tagBefore = document.getElementById("tag-before");
    const tagAfter = document.getElementById("tag-after");

    function show(comparison) {
        before.src = "images/" + comparison.id + "-before.webp";
        after.src = "images/" + comparison.id + "-after.webp";
        before.alt = comparison.name + ": the picture without the effect";
        after.alt = comparison.name + ": the picture with vkPost";
        frame.classList.toggle("pixels", !!comparison.pixels);
        title.textContent = comparison.name;
        text.textContent = comparison.text;
        config.textContent = comparison.config;
        tagBefore.textContent = comparison.before || "Without";
        tagAfter.textContent = comparison.after || "With vkPost";
        for (const button of picker.querySelectorAll("button"))
            button.setAttribute("aria-pressed", String(button.dataset.id === comparison.id));
    }

    for (const comparison of comparisons) {
        const button = document.createElement("button");
        button.type = "button";
        button.textContent = comparison.name;
        button.dataset.id = comparison.id;
        button.setAttribute("aria-pressed", "false");
        button.addEventListener("click", () => show(comparison));
        // the next pictures load when the pointer comes near
        button.addEventListener("pointerenter", () => {
            new Image().src = "images/" + comparison.id + "-before.webp";
            new Image().src = "images/" + comparison.id + "-after.webp";
        }, { once: true });
        picker.appendChild(button);
    }
    show(comparisons[0]);

    function place(value) {
        frame.style.setProperty("--pos", value + "%");
    }
    range.addEventListener("input", () => place(range.value));
    // dragging anywhere in the picture moves the divider to the pointer
    frame.addEventListener("pointerdown", (event) => {
        if (event.button !== 0)
            return;
        event.preventDefault(); // no dragging of the picture itself
        const box = frame.getBoundingClientRect();
        const move = (e) => {
            const value = Math.min(100, Math.max(0, ((e.clientX - box.left) / box.width) * 100));
            range.value = value;
            place(value);
        };
        const stop = () => {
            frame.removeEventListener("pointermove", move);
            frame.removeEventListener("pointerup", stop);
            frame.removeEventListener("pointercancel", stop);
        };
        move(event);
        frame.setPointerCapture(event.pointerId);
        frame.addEventListener("pointermove", move);
        frame.addEventListener("pointerup", stop);
        frame.addEventListener("pointercancel", stop);
    });

    // the install tabs: arrow keys move between them
    const tabs = Array.from(document.querySelectorAll('[role="tab"]'));
    function select(tab) {
        for (const other of tabs) {
            const selected = other === tab;
            other.setAttribute("aria-selected", String(selected));
            other.tabIndex = selected ? 0 : -1;
            document.getElementById(other.getAttribute("aria-controls")).hidden = !selected;
        }
    }
    tabs.forEach((tab, i) => {
        tab.addEventListener("click", () => select(tab));
        tab.addEventListener("keydown", (event) => {
            const step = event.key === "ArrowRight" ? 1 : event.key === "ArrowLeft" ? -1 : 0;
            if (!step)
                return;
            const next = tabs[(i + step + tabs.length) % tabs.length];
            select(next);
            next.focus();
            event.preventDefault();
        });
    });
})();
