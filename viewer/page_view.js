// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The page the person watches: its picture, and what has the keyboard for it.

const LEAVING = ["Control", "Alt", "Shift"];

// Finds the keys that leave the page: Control, Alt and Shift, pressed together
// and let go of without any other key in between.
export class LeavingKeys {
  #down = new Set();
  #had = new Set(); // Since none was down.

  press({ code }) {
    this.#down.add(code);
    this.#had.add(code);
  }

  // Returns whether this was it.
  release({ code }) {
    this.#down.delete(code);
    if (this.#down.size > 0) {
      return false;
    }
    // By place: with Shift, some layouts call Alt something else.
    const had = [...this.#had].map((one) => one.replace(/(Left|Right)$/, ""));
    this.#had.clear();
    return (
      had.length === LEAVING.length && LEAVING.every((key) => had.includes(key))
    );
  }

  forget() {
    this.#down.clear();
    this.#had.clear();
  }
}

// How large a picture has to be to look sharp at this size, in CSS pixels.
export function limitsFor(width, height, density) {
  return {
    maxWidth: Math.max(1, Math.ceil(width * density)),
    maxHeight: Math.max(1, Math.ceil(height * density)),
  };
}

export class PageView {
  // For PersonInput: what shows the picture, and what has the keyboard.
  surface;
  keyboard;

  #frame;
  #message;
  #drawing;
  #onLeave;

  // |onLeave()| hears that the person wants the keyboard back, or that the page
  // cannot have it any more. |onResize({maxWidth, maxHeight})| hears how many pixels
  // of the screen the picture has, now and whenever that changes. |onUse()| hears
  // that the person clicks or presses a key.
  constructor(element, { onLeave, onResize, onUse }) {
    this.#frame = element.querySelector(".frame");
    this.#message = element.querySelector(".message");
    this.surface = element.querySelector("canvas");
    this.keyboard = element.querySelector("textarea");
    this.#drawing = this.surface.getContext("2d");
    this.#onLeave = onLeave;
    new ResizeObserver(() => onResize(this.limits())).observe(this.#frame);
    this.surface.addEventListener("mousedown", onUse);
    this.keyboard.addEventListener("keydown", onUse);
    const keys = new LeavingKeys();
    this.keyboard.addEventListener("keydown", (event) => keys.press(event));
    this.keyboard.addEventListener("blur", () => keys.forget());
    this.keyboard.addEventListener("keyup", (event) => {
      if (keys.release(event)) {
        onLeave();
      }
    });
  }

  // |tab| is one of the state, or null. |kind| is of the situation.
  render({ kind, tab, takesInput }) {
    this.#frame.dataset.kind = kind;
    const hasCrashed = tab?.crashed ?? false;
    this.#message.hidden = !hasCrashed;
    this.surface.hidden = hasCrashed;
    this.surface.setAttribute("aria-label", tab?.title || "The page");
    this.surface.style.cursor = takesInput ? tab.cursor : "default";
    const hadKeyboard = document.activeElement === this.keyboard;
    this.keyboard.disabled = !takesInput;
    if (hadKeyboard && !takesInput) {
      this.#onLeave();
    }
  }

  limits() {
    const { clientWidth, clientHeight } = this.#frame;
    return limitsFor(clientWidth, clientHeight, window.devicePixelRatio);
  }

  // For the next pictures. |width| and |height| are pixels of the picture, the
  // others those of the page.
  setSize({ width, height, pageWidth, pageHeight }) {
    Object.assign(this.surface, { width, height }); // Also makes it empty.
    this.#frame.style.setProperty("--shape", `${pageWidth} / ${pageHeight}`);
  }

  draw(image) {
    this.#drawing.drawImage(image, 0, 0);
  }

  clear() {
    const { width, height } = this.surface;
    this.#drawing.clearRect(0, 0, width, height);
  }
}
