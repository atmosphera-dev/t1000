// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The switch for the sound of a tab.

export class SoundView {
  #element;
  #switch;
  #onHide;

  // |onTurn(on)| hears what the person wants. |onHide| is called when the switch goes
  // while it has the keyboard.
  constructor(element, { onTurn, onHide }) {
    this.#element = element;
    this.#switch = element.querySelector("input");
    this.#onHide = onHide;
    this.#switch.addEventListener("change", () => onTurn(this.#switch.checked));
  }

  render({ isShown, isOn }) {
    const hadKeyboard = this.#element.contains(document.activeElement);
    this.#element.hidden = !isShown;
    this.#switch.checked = isOn;
    if (hadKeyboard && !isShown) {
      this.#onHide();
    }
  }
}
