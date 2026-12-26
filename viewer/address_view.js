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
  const parameters = (address.query ?? []).map(({ name, value }, i) => ({
    ...line(i === 0 ? "query" : "", value === null ? name.text : value.text),
    ...(value !== null && {
      name: `${name.text}=`,
      text: value.text,
      absent: false,
    }),
  }));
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

function makeElement(name, className, ...content) {
  const element = document.createElement(name);
  element.className = className;
  element.append(...content); // Strings become text, not markup.
  return element;
}

export class AddressView {
  #element;
  #shown = null;

  constructor(element) {
    this.#element = element;
  }

  // |address| is from readAddress(), or null to show nothing.
  render(address) {
    const shown = address?.full ?? null;
    if (shown === this.#shown) {
      return; // Or a selection in it would be lost.
    }
    this.#shown = shown;
    this.#element.hidden = address === null;
    const lines = address === null ? [] : addressLines(address);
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
