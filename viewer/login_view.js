// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Asks for the user name and the password that a server wants before it shows a page.
// They go to T1000 for that server, and nowhere else.

import { Overlay } from "./overlay.js";

// What to show of |login|, which is one of the state. The realm is in the words of
// the server, so it stands in quotes and behind the origin.
export function describeLogin({ origin, realm, unencrypted }) {
  return {
    title: `${origin} wants a user name and a password`,
    text: realm ? `It calls this place "${realm}".` : "",
    warning: unencrypted
      ? "This connection is not encrypted: others in the network can read the " +
        "password."
      : "",
  };
}

export class LoginView {
  #overlay;
  #part;
  #onSignIn;
  #login = null;
  #tried = null; // The handle of the one that was answered last.

  // |onSignIn(login, user, password)| and |onCancel(login)| hear what the person
  // wants. For the others see Overlay.
  constructor(element, { onSignIn, onCancel, onMiss, onDone }) {
    this.#onSignIn = onSignIn;
    this.#part = {
      title: element.querySelector("h2"),
      text: element.querySelector(".text"),
      warning: element.querySelector(".warning"),
      user: element.querySelector(".user"),
      password: element.querySelector(".password"),
      wrong: element.querySelector(".wrong"),
      no: element.querySelector(".no"),
      yes: element.querySelector(".yes"),
    };
    const { no, yes, user, password } = this.#part;
    const box = element.querySelector("[role=dialog]");
    this.#overlay = new Overlay(element, box, { onMiss, onDone });
    this.#overlay.onClick(yes, () => this.#signIn());
    this.#overlay.onClick(no, () => {
      const login = this.#login;
      this.#empty();
      onCancel(login);
    });
    this.#overlay.onEnter(user, () => password.focus());
    this.#overlay.onEnter(password, () => this.#signIn());
  }

  // |login| is one of the state, or null. |mayAnswer|: not somebody who only watches.
  // |isAnswering|: T1000 has not said yet what came of it. |wasWrong|: the server did not take what the person has sent last.
  // |isFromPage|: the page had the keyboard until now.
  render(login, { mayAnswer, isAnswering, wasWrong, isFromPage }) {
    const part = this.#part;
    const isOff = !mayAnswer || isAnswering;
    for (const button of [part.yes, part.no]) {
      button.setAttribute("aria-disabled", isOff);
    }
    // It keeps the keyboard, so that nothing goes on to the page.
    part.user.readOnly = isOff;
    part.password.readOnly = isOff;
    const isWrong = wasWrong && this.#tried === login?.login;
    const problem = isWrong ? "This is not right. Try again." : "";
    if (part.wrong.textContent !== problem) {
      part.wrong.textContent = problem;
    }
    this.#login = login;
    if (login === null) {
      this.#empty(); // Also if somebody else has answered meanwhile.
    }
    this.#overlay.show(login?.login ?? null, {
      isFromPage,
      fill: () => this.#fill(login),
    });
  }

  #fill(login) {
    const part = this.#part;
    const { title, text, warning } = describeLogin(login);
    part.title.textContent = title;
    part.text.textContent = text; // Never markup.
    part.warning.textContent = warning;
    this.#empty();
  }

  #empty() {
    this.#part.user.value = "";
    this.#part.password.value = "";
  }

  #signIn() {
    const { yes, user, password } = this.#part;
    if (yes.getAttribute("aria-disabled") !== "true") {
      const secret = password.value;
      password.value = ""; // It has no business here any more.
      password.focus(); // For another try, and not on a button.
      this.#tried = this.#login.login;
      this.#onSignIn(this.#login, user.value, secret);
    }
  }
}
