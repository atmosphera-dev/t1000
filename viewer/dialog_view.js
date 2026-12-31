// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Shows a dialog of the page over its picture, and has the buttons to answer it.

import { Overlay } from "./overlay.js";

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
// does not say anything with what they have typed. If they left what was |offered|,
// T1000 has all of that, and the viewer only the start of a long one.
export function textOfAnswer({ kind }, accept, typed, offered) {
  return accept && kind === "prompt" && typed !== offered ? typed : null;
}

export class DialogView {
  #overlay;
  #part;
  #onAnswer;
  #dialog = null;
  #offered = ""; // What the field had at first.

  // |onAnswer(dialog, accept, text)| hears what the person says; see textOfAnswer().
  // For the others see Overlay.
  constructor(element, { onAnswer, onMiss, onDone }) {
    this.#onAnswer = onAnswer;
    this.#part = {
      title: element.querySelector("h2"),
      text: element.querySelector(".text"),
      field: element.querySelector("input"),
      no: element.querySelector(".no"),
      yes: element.querySelector(".yes"),
    };
    const { no, yes, field } = this.#part;
    const box = element.querySelector("[role=alertdialog]");
    this.#overlay = new Overlay(element, box, { onMiss, onDone });
    this.#overlay.onClick(yes, () => this.#answer(true));
    this.#overlay.onClick(no, () => this.#answer(false));
    this.#overlay.onEnter(field, () => this.#answer(true));
  }

  // |dialog| is one of the state, or null. |mayAnswer|: not somebody who only watches.
  // |isAnswering|: the person has answered, and T1000 has not said yet that it is over.
  // |isFromPage|: the page had the keyboard until now.
  render(dialog, { mayAnswer, isAnswering, isFromPage }) {
    const isOff = !mayAnswer || isAnswering;
    for (const button of [this.#part.yes, this.#part.no]) {
      button.setAttribute("aria-disabled", isOff);
    }
    this.#part.field.readOnly = isOff;
    this.#dialog = dialog;
    this.#overlay.show(dialog?.dialog ?? null, {
      isFromPage,
      fill: () => this.#fill(dialog),
    });
  }

  #fill(dialog) {
    const part = this.#part;
    const { title, text, hasField, yes, no } = describeDialog(dialog);
    part.title.textContent = title;
    part.text.textContent = text; // Never markup.
    part.field.hidden = !hasField;
    part.field.value = dialog.suggestion;
    this.#offered = part.field.value; // Without line breaks.
    part.yes.textContent = yes;
    part.no.textContent = no ?? "";
    part.no.hidden = no === null;
  }

  #answer(accept) {
    const { yes, field } = this.#part;
    if (yes.getAttribute("aria-disabled") !== "true") {
      const text = textOfAnswer(
        this.#dialog,
        accept,
        field.value,
        this.#offered,
      );
      this.#onAnswer(this.#dialog, accept, text);
    }
  }
}
