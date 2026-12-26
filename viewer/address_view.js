// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Shows an address part by part, and nothing shortened.

// The lines for what readAddress() gives: |label|, |name| of a parameter with its
// "=", |text|, and whether it only stands for something that is |absent|.
export function addressLines(address) {
  const line = (label, text, absent = false) => ({
    label,
    name: "",
    text: text || "none",
    absent: absent || text === "",
  });
  const isOpaque = !address.full.startsWith(`${address.scheme}://`);
  const parameters = (address.query ?? []).map(({ name, value }, i) => {
    const label = i === 0 ? "query" : "";
    if (value !== null) {
      const { text } = value;
      return { label, name: `${name.text}=`, text, absent: false };
    }
    return line(label, name.text || "empty", name.text === "");
  });
  return [
    line("scheme", address.scheme + (isOpaque ? ":" : "://")),
    // Only some have one, and mostly to fake a host.
    ...(address.user.text ? [line("user", address.user.text)] : []),
    line("host", address.subdomain),
    line("domain", address.domain),
    line("port", address.port, address.isUsualPort),
    line("path", address.path.text),
    ...(parameters.length > 0 ? parameters : [line("query", "")]),
    line("fragment", address.fragment?.text ?? ""),
  ];
}

// For an address that nobody can take apart, or not yet.
export function wholeAddress(address) {
  return [{ label: "address", name: "", text: address, absent: false }];
}

function makeElement(name, className, ...content) {
  const element = document.createElement(name);
  element.className = className;
  element.append(...content); // Strings become text, not markup.
  return element;
}

const HEADING = "Last address the agent asked for";
const CHANGING = "Changing: not the address of this page";

export class AddressView {
  #element;
  #shown = "[]";

  constructor(element) {
    this.#element = element;
  }

  // |lines| are from addressLines() or wholeAddress(). None hide the view.
  // |isChanging|: the page on the screen may have another address.
  render(lines, isChanging) {
    this.#element.querySelector("p").textContent = isChanging
      ? CHANGING
      : HEADING;
    this.#element.classList.toggle("changing", isChanging);
    const shown = JSON.stringify(lines);
    if (shown === this.#shown) {
      return; // Or a selection in it would be lost.
    }
    this.#shown = shown;
    this.#element.hidden = lines.length === 0;
    this.#element
      .querySelector("dl")
      .replaceChildren(
        ...lines.flatMap(({ label, name, text, absent }) => [
          makeElement("dt", "", label),
          makeElement(
            "dd",
            absent ? "absent" : "",
            ...(name ? [makeElement("span", "name", name)] : []),
            text,
          ),
        ]),
      );
  }
}
