// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A box over the picture of the page, in which a person answers something. It comes
// while they may be typing for the page, so it takes the keyboard as a whole: no
// button gets pressed by that, and no field gets a password that was not for it.

const EDITING = ["Backspace", "Delete"];

// Whether a key is a part of a text or presses something, and not a way to get around
// or a command to the browser.
export function isTyping({ key, ctrlKey, altKey, metaKey }) {
  return (
    (key.length === 1 || EDITING.includes(key)) &&
    !ctrlKey &&
    !altKey &&
    !metaKey
  );
}

// Finds out whether a click is an answer to what the person saw when they pressed.
export class Presses {
  #latest = null; // Until its click: what was |shown|, and what was pressed.

  // |source| tells a key from the mouse, and one finger from another.
  press(shown, source) {
    this.#latest = { shown, source };
  }

  // |source| was let go. Returns a function that forgets its press, if that is still
  // the latest one: a click may come right after this.
  release(source) {
    const ended = this.#latest?.source === source ? this.#latest : null;
    return () => {
      if (ended !== null && this.#latest === ended) {
        this.#latest = null;
      }
    };
  }

  // |count| is the "detail" of the click. Without a press before, a program has
  // clicked, like a screen reader.
  isMeant(shown, count) {
    const latest = this.#latest;
    this.#latest = null;
    // The second half of a double-click is no answer.
    return count <= 1 && (latest === null || latest.shown === shown);
  }
}

const sourceOf = ({ pointerId, code }) =>
  pointerId === undefined ? `key ${code}` : `pointer ${pointerId}`;

export class Overlay {
  #element;
  #box;
  #onDone;
  #presses = new Presses();
  #shown = null;
  #isFromPage = false; // Whether the person was typing there when it opened.
  #before = null; // What had the keyboard then, if that was not the page.

  // |box| is the part of |element| that takes the keyboard. |onMiss()| hears that the
  // person goes on typing for the page, which does not get it. |onDone()| hears that
  // it is gone and had the keyboard, and nothing else is there to have it again.
  constructor(element, box, { onMiss, onDone }) {
    this.#element = element;
    this.#box = box;
    this.#onDone = onDone;
    box.addEventListener("keydown", (event) => {
      if (this.#isFromPage && event.target === box && isTyping(event)) {
        onMiss();
      }
    });
    for (const press of ["pointerdown", "keydown"]) {
      box.addEventListener(press, (event) => {
        if (!event.repeat && event.target.closest("button")) {
          this.#presses.press(this.#shown, sourceOf(event));
        }
      });
    }
    for (const end of ["pointerup", "pointercancel", "keyup"]) {
      addEventListener(end, (event) => {
        // Its click comes right after this, but that of a finger may take longer.
        if (event.type !== "pointerup" || event.pointerType !== "touch") {
          setTimeout(this.#presses.release(sourceOf(event)));
        }
      });
    }
  }

  get hasKeyboard() {
    return this.#element.contains(document.activeElement);
  }

  // Shows what has the name |shown|, or nothing if that is null. |fill()| writes it
  // into the box, and is called only if it is another one than before: or what the
  // person has typed would be lost. |isFromPage|: the page had the keyboard until now.
  show(shown, { isFromPage, fill }) {
    const hadKeyboard = this.hasKeyboard;
    const wasShown = this.#shown !== null;
    if (shown === this.#shown) {
      return;
    }
    this.#shown = shown;
    this.#element.hidden = shown === null;
    if (shown === null) {
      if (hadKeyboard) {
        this.#giveBack();
      }
      return;
    }
    fill();
    const { activeElement } = document;
    if (!hadKeyboard || !wasShown) {
      this.#isFromPage = isFromPage;
      const isNothing = isFromPage || activeElement === document.body;
      this.#before = isNothing ? null : activeElement;
    }
    if (hadKeyboard || isFromPage || activeElement === document.body) {
      this.#box.focus();
    }
  }

  onClick(button, act) {
    button.addEventListener("click", ({ detail }) => {
      const isMeant = this.#presses.isMeant(this.#shown, detail);
      if (isMeant && button.getAttribute("aria-disabled") !== "true") {
        act();
      }
    });
  }

  onEnter(field, act) {
    field.addEventListener("keydown", ({ key, isComposing, repeat }) => {
      // Not the one that ends the work of an input method.
      if (key === "Enter" && !isComposing && !repeat) {
        act();
      }
    });
  }

  #giveBack() {
    if (this.#before?.checkVisibility()) {
      this.#before.focus();
    } else {
      this.#onDone();
    }
  }
}
