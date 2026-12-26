// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Says what is going on, and has the buttons for it.

// Nothing is written twice, or a screen reader would say it again.
function setText(element, text) {
  if (element.textContent !== text) {
    element.textContent = text;
  }
  element.hidden = text === "";
}

export class StatusView {
  #element;
  #part;

  // |onBlindfold(on)| hears what the person wants it to be.
  constructor(element, { onHelp, onGiveBack, onBlindfold }) {
    this.#element = element;
    this.#part = {
      title: element.querySelector("h1"),
      reason: element.querySelector("blockquote"),
      text: element.querySelector(".text"),
      command: element.querySelector(".command"),
      blindfold: element.querySelector(".blindfold"),
      blindfoldSwitch: element.querySelector(".blindfold > input"),
      help: element.querySelector(".help"),
      giveBack: element.querySelector(".give-back"),
      failure: element.querySelector(".failure"),
    };
    const { help, giveBack, blindfoldSwitch } = this.#part;
    this.#onClick(help, onHelp);
    this.#onClick(giveBack, onGiveBack);
    this.#onClick(blindfoldSwitch, () => onBlindfold(blindfoldSwitch.checked));
    // It shows what is true, not what somebody wishes: T1000 has to answer first.
    blindfoldSwitch.addEventListener("click", (event) =>
      event.preventDefault(),
    );
  }

  // |situation| is from describeSituation(). |failure| says what did not work, or
  // is "".
  render(situation, failure) {
    const part = this.#part;
    const focused = document.activeElement;
    this.#element.dataset.kind = situation.kind;
    setText(part.title, situation.title);
    setText(part.reason, situation.reason);
    setText(part.text, situation.text);
    setText(part.failure, failure);
    part.command.hidden = !situation.showsCommand;
    part.blindfold.hidden = situation.blindfold === null;
    part.blindfoldSwitch.checked = situation.blindfold === true;
    part.help.hidden = situation.action !== "help";
    part.giveBack.hidden = situation.action !== "give-back";
    part.help.setAttribute("aria-disabled", situation.isActing);
    part.giveBack.setAttribute("aria-disabled", situation.isActing);
    part.blindfoldSwitch.setAttribute("aria-disabled", situation.isTurning);
    if (this.#element.contains(focused) && focused.closest("[hidden]")) {
      this.focus(); // The button that had it is gone.
    }
  }

  // Gives the keyboard to the panel. The next Tab goes to the first control.
  focus() {
    this.#part.title.focus();
  }

  #onClick(control, act) {
    control.addEventListener("click", (event) => {
      // The second half of a double-click is no decision: what the first one led to
      // has not been read yet.
      const isAgain = event.detail > 1;
      if (!isAgain && control.getAttribute("aria-disabled") !== "true") {
        act();
      }
    });
  }
}
