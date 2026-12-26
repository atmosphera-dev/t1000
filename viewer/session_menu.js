// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The menu with all sessions and their tabs.

export class SessionMenu {
  #element;
  #shown = "";

  // |onChoose(id)| hears what the person wants to see.
  constructor(element, { onChoose }) {
    this.#element = element;
    element.addEventListener("change", () => onChoose(element.value));
  }

  // |entries| are {id, label}, and |chosen| is the ID of one of them.
  render(entries, chosen) {
    // An open menu would close if its entries were made anew each time.
    const shown = JSON.stringify(entries);
    if (shown !== this.#shown) {
      this.#shown = shown;
      this.#element.replaceChildren(
        ...entries.map(({ id, label }) => new Option(label, id)),
      );
      this.#element.hidden = entries.length === 0;
    }
    this.#element.value = chosen;
  }
}
