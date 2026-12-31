// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Remembers what a person did that never reached the page, until they know it.

// For people: the messages of T1000 speak to agents.
export function describeLostInput({ code, message }) {
  switch (code) {
    case "page-changed":
      return (
        "The page changed at that moment, so your last click or key did not " +
        "count. Look at it again."
      );
    case "unknown-subscription":
    case "no-picture":
    case "closed":
      return (
        "The page was not there at that moment, so your last click or key did " +
        "not count."
      );
    case "dialog-open":
      return (
        "The page opened a dialog at that moment, so what you did last did " +
        "not reach it. Answer the dialog, and do again what is missing."
      );
    case "login-needed":
      return (
        "The page wanted a login at that moment, so what you did last did not " +
        "reach it. Look at it again."
      );
    case "blindfold-changed":
      return (
        "Somebody turned the blindfold on or off, so what you did last did " +
        "not reach the page. Do it again."
      );
    case "not-in-control":
      return (
        "You did not have control at that moment, so what you did last did not " +
        "reach the page."
      );
    case "no-answer":
    case "no-page":
    case "refused":
      return (
        "The page did not take what you did last. It may be busy. Look at it, " +
        "and do again what is missing."
      );
    default:
      return `What you did last did not reach the page: ${message}`;
  }
}

const LETS_AGENTS_SEE = {
  "control.give": {
    refusal: "You still have control.",
    decision: 'If the page is right, press "Give control" once more.',
  },
  "blindfold.off": {
    refusal: "The blindfold is still on.",
    decision: "If the page is right, turn it off once more.",
  },
};

// By session, as control is about all of its tabs.
export class LostInput {
  #sessions = new Map(); // {failure, refused}

  // |failure| is {code, message}.
  note(session, failure) {
    this.#sessions.set(session, { failure, refused: null });
  }

  // Whether |method| may let agents see the page again. If not, textFor() says why
  // from now on, and the next time it may: then the person has decided.
  mayDo(method, session) {
    const lost = this.#sessions.get(session);
    if (!lost || lost.refused === method) {
      return true;
    }
    lost.refused = method;
    return false;
  }

  // What to tell the person, or "".
  textFor(session) {
    const lost = this.#sessions.get(session);
    if (!lost) {
      return "";
    }
    const text = describeLostInput(lost.failure);
    const why = LETS_AGENTS_SEE[lost.refused];
    return why ? `${why.refusal} ${text} ${why.decision}` : text;
  }

  forget(session) {
    this.#sessions.delete(session);
  }
}
