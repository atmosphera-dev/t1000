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
  constructor(element, { onTake, onGive, onBlindfold }) {
    this.#element = element;
    this.#part = {
      title: element.querySelector("h1"),
      reason: element.querySelector("blockquote"),
      text: element.querySelector(".text"),
      command: element.querySelector(".command"),
      blindfold: element.querySelector(".blindfold"),
      blindfoldSwitch: element.querySelector(".blindfold > input"),
      take: element.querySelector(".take"),
      give: element.querySelector(".give"),
      failure: element.querySelector(".failure"),
    };
    const { take, give, blindfoldSwitch } = this.#part;
    this.#onClick(take, onTake);
    this.#onClick(give, onGive);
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
    part.take.hidden = situation.action !== "take";
    part.give.hidden = situation.action !== "give";
    part.take.setAttribute("aria-disabled", situation.isActing);
    part.give.setAttribute("aria-disabled", situation.isActing);
    part.blindfoldSwitch.setAttribute("aria-disabled", situation.isTurning);
    if (this.#element.contains(focused) && focused.closest("[hidden]")) {
      this.focus(); // The button that had it is gone.
    }
  }

  // Somebody tries to use the page without control: the button that they need lights up
  // for a moment.
  pointOutTake() {
    const { take } = this.#part;
    take.scrollIntoView({ block: "nearest" });
    const lit = { boxShadow: "0 0 0 4px var(--you)" };
    const unlit = { boxShadow: "0 0 0 4px transparent" };
    take.animate([lit, { ...lit, offset: 0.7 }, unlit], 1000);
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
