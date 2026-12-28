// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Shows a dialog of the page over its picture, and has the buttons to answer it.

const ANSWERS = {
  alert: { yes: "OK", no: null },
  confirm: { yes: "OK", no: "Cancel" },
  prompt: { yes: "OK", no: "Cancel" },
  leave: { yes: "Leave", no: "Stay" },
};

// What to show of |dialog|, which is one of the state. Everything in it comes from
// the page, so the title says whose words these are. |no| is null if there is only one
// answer.
export function describeDialog({ kind, text, origin }) {
  const isLeaving = kind === "leave";
  return {
    title: `${origin || "The page"} ${isLeaving ? "asks" : "says"}`,
    text: isLeaving
      ? "Leave this page? What was entered there may get lost."
      : text,
    hasField: kind === "prompt",
    ...(ANSWERS[kind] ?? ANSWERS.confirm),
  };
}

export class DialogView {
  #element;
  #part;
  #onAnswer;
  #dialog = null;

  // |onAnswer(dialog, accept, text)| hears what the person says. |text| is null
  // if there is no field.
  constructor(element, { onAnswer }) {
    this.#element = element;
    this.#onAnswer = onAnswer;
    this.#part = {
      title: element.querySelector("h2"),
      text: element.querySelector(".text"),
      field: element.querySelector("input"),
      no: element.querySelector(".no"),
      yes: element.querySelector(".yes"),
    };
    const { no, yes, field } = this.#part;
    this.#onClick(yes, () => this.#answer(true));
    this.#onClick(no, () => this.#answer(false));
    field.addEventListener("keydown", (event) => {
      // Not the one that ends the work of an input method.
      if (event.key === "Enter" && !event.isComposing) {
        this.#answer(true);
      }
    });
  }

  // |dialog| is one of the state, or null. |isAnswering|: the person has answered,
  // and T1000 has not said yet that it is over.
  render(dialog, isAnswering) {
    const part = this.#part;
    this.#element.hidden = dialog === null;
    for (const button of [part.yes, part.no]) {
      button.setAttribute("aria-disabled", isAnswering);
    }
    if (dialog?.dialog === this.#dialog?.dialog) {
      return; // Or what the person has typed would be lost.
    }
    this.#dialog = dialog;
    if (dialog === null) {
      return;
    }
    const { title, text, hasField, yes, no } = describeDialog(dialog);
    part.title.textContent = title;
    part.text.textContent = text; // Never markup.
    part.field.hidden = !hasField;
    part.field.value = dialog.suggestion;
    part.yes.textContent = yes;
    part.no.textContent = no ?? "";
    part.no.hidden = no === null;
  }

  #answer(accept) {
    const { yes, field } = this.#part;
    if (yes.getAttribute("aria-disabled") !== "true") {
      const text = this.#dialog.kind === "prompt" ? field.value : null;
      this.#onAnswer(this.#dialog, accept, text);
    }
  }

  #onClick(button, act) {
    button.addEventListener("click", (event) => {
      // The second half of a double-click in the page is no answer.
      if (event.detail <= 1) {
        act();
      }
    });
  }
}
