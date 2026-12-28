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

// What to send with an answer: the text of a prompt, or null. A person who cancels
// does not say anything with what they have typed.
export function textOfAnswer({ kind }, accept, typed) {
  return accept && kind === "prompt" ? typed : null;
}

// Whether a key is a part of a text or presses something, and not a way to get around
// or a command to the browser.
export function isTyping({ key, ctrlKey, altKey, metaKey }) {
  return key.length === 1 && !ctrlKey && !altKey && !metaKey;
}

export class DialogView {
  #element;
  #part;
  #onAnswer;
  #onMiss;
  #onDone;
  #dialog = null;
  #isFromPage = false; // Whether the person was typing there when it opened.

  // |onAnswer(dialog, accept, text)| hears what the person says; see textOfAnswer().
  // |onMiss()| hears that they go on typing for the page, which does not get it.
  // |onDone()| hears that the dialog is gone and had the keyboard.
  constructor(element, { onAnswer, onMiss, onDone }) {
    this.#element = element;
    this.#onAnswer = onAnswer;
    this.#onMiss = onMiss;
    this.#onDone = onDone;
    this.#part = {
      box: element.querySelector("[role=alertdialog]"),
      title: element.querySelector("h2"),
      text: element.querySelector(".text"),
      field: element.querySelector("input"),
      no: element.querySelector(".no"),
      yes: element.querySelector(".yes"),
    };
    const { box, no, yes, field } = this.#part;
    box.addEventListener("keydown", (event) => {
      if (this.#isFromPage && event.target === box && isTyping(event)) {
        this.#onMiss();
      }
    });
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
  // and T1000 has not said yet that it is over. |isFromPage|: the page had the
  // keyboard until now.
  render(dialog, { isAnswering, isFromPage }) {
    const part = this.#part;
    const hadKeyboard = this.#element.contains(document.activeElement);
    this.#element.hidden = dialog === null;
    for (const button of [part.yes, part.no]) {
      button.setAttribute("aria-disabled", isAnswering);
    }
    if (dialog?.dialog === this.#dialog?.dialog) {
      return; // Or what the person has typed would be lost.
    }
    this.#dialog = dialog;
    if (dialog === null) {
      if (hadKeyboard) {
        this.#onDone();
      }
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
    if (hadKeyboard || isFromPage || document.activeElement === document.body) {
      // Not a button or the field: whoever is typing for the page would press the
      // one, or write a password into the other.
      part.box.focus();
      this.#isFromPage = isFromPage;
    }
  }

  #answer(accept) {
    const { yes, field } = this.#part;
    if (yes.getAttribute("aria-disabled") !== "true") {
      const text = textOfAnswer(this.#dialog, accept, field.value);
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
