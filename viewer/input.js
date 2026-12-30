// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Passes on what a person does with a mouse and a keyboard to the tab they see.

const BUTTONS = ["left", "middle", "right"]; // By MouseEvent.button.
const LINE_PIXELS = 16; // For a wheel that counts lines.

// A place in the window, as a mouse event has it, in pixels of a picture that
// fills the content of |element| at any size. |element| must have no padding.
export function pictureScale(element, picture) {
  const outside = element.getBoundingClientRect();
  // CSS transforms change |outside|, and nothing else here.
  const zoomX = outside.width / element.offsetWidth;
  const zoomY = outside.height / element.offsetHeight;
  return {
    left: outside.left + element.clientLeft * zoomX,
    top: outside.top + element.clientTop * zoomY,
    x: picture.width / (element.clientWidth * zoomX),
    y: picture.height / (element.clientHeight * zoomY),
  };
}

export function toPicture({ clientX, clientY }, element, picture) {
  const scale = pictureScale(element, picture);
  return {
    x: (clientX - scale.left) * scale.x,
    y: (clientY - scale.top) * scale.y,
  };
}

// How far a wheel moves the page, in pixels of the picture.
export function wheelDistance(event, element, picture) {
  const scale = pictureScale(element, picture);
  switch (event.deltaMode) {
    case 1:
      return {
        right: event.deltaX * LINE_PIXELS * scale.x,
        down: event.deltaY * LINE_PIXELS * scale.y,
      };
    case 2:
      return {
        right: event.deltaX * picture.width,
        down: event.deltaY * picture.height,
      };
    default:
      return { right: event.deltaX * scale.x, down: event.deltaY * scale.y };
  }
}

// 1, 2 or 3 for any number of clicks in a row, as text fields count them.
export function clicksIn(detail) {
  return detail < 1 ? 1 : ((detail - 1) % 3) + 1;
}

// What a "keydown" is for: "text" if its text comes in another event, "paste" if
// the browser answers it with a "paste" event, or "key".
export function useOfKey(event) {
  if (
    event.isComposing ||
    ["Dead", "Process", "Unidentified"].includes(event.key)
  ) {
    return "text";
  }
  const isPaste =
    (event.key.toLowerCase() === "v" &&
      event.ctrlKey !== event.metaKey &&
      !event.altKey) ||
    (event.key === "Insert" &&
      event.shiftKey &&
      !event.ctrlKey &&
      !event.metaKey &&
      !event.altKey);
  return isPaste ? "paste" : "key";
}

const MODIFIERS = ["Shift", "Control", "Alt", "AltGraph", "Meta"];

// Between attach() and detach(), everything a person does on |surface|, which
// shows the picture, and in |keyboard|, a text field that has the keyboard while
// they work on the page. It takes compositions and pastes, and stays empty. All of
// it goes to the page, also the Tab key.
//
// |picture| returns the picture on the screen or null, like "current" of
// TabPictures. |onFailed({subscription, code, message, lost})| hears that |lost|
// messages for the pictures of |subscription| did not reach the page. That can come
// after detach(), and after the person has gone to another tab. Without a picture
// there is nothing to refer to: then |subscription| is null, and the code
// "no-picture".
//
// |onUse()| hears that the person uses the page, right before a click, a key or a text
// is sent. What it sends comes before that. Moving the mouse, scrolling and keys like
// Shift alone are no use.
export class PersonInput {
  #connection;
  #surface;
  #keyboard;
  #picture;
  #onFailed;
  #onUse;
  #attached = null; // An AbortController.
  #keys = new Map(); // What is down: names by code.
  #buttons = new Map(); // What is down: clicks by name.
  #place = null; // Where the mouse was last.

  constructor({
    connection,
    surface,
    keyboard,
    picture,
    onFailed = () => {},
    onUse = () => {},
  }) {
    this.#connection = connection;
    this.#surface = surface;
    this.#keyboard = keyboard;
    this.#picture = picture;
    this.#onFailed = onFailed;
    this.#onUse = onUse;
    connection.listen({
      changed: () => this.#forgetHeld(), // T1000 has let go of it.
      message: (method, params) => this.#onMessage(method, params),
    });
  }

  attach() {
    if (this.#attached) {
      return;
    }
    this.#attached = new AbortController();
    const { signal } = this.#attached;
    const listen = (element, handlers) => {
      for (const [name, handler] of Object.entries(handlers)) {
        element.addEventListener(name, (event) => handler(event), {
          signal,
          passive: false,
        });
      }
    };
    listen(this.#surface, {
      pointerdown: (event) => this.#onPointerDown(event),
      pointermove: (event) => this.#onPointerMove(event),
      pointercancel: () => this.#releaseButtons(),
      lostpointercapture: () => this.#releaseButtons(),
      mousedown: (event) => this.#onMouseDown(event),
      mouseup: (event) => this.#onMouseUp(event),
      contextmenu: (event) => event.preventDefault(),
      wheel: (event) => this.#onWheel(event),
    });
    listen(this.#keyboard, {
      keydown: (event) => this.#onKeyDown(event),
      keyup: (event) => this.#onKeyUp(event),
      input: (event) => this.#onInput(event),
      compositionend: (event) => this.#onComposed(event),
      paste: (event) => this.#onPaste(event),
      blur: () => this.#releaseAll(),
    });
  }

  // Lets go of what is held. What was sent before still arrives, and a command
  // that is called next, like "help.give-back", comes after it.
  detach() {
    if (!this.#attached) {
      return;
    }
    this.#releaseAll();
    this.#attached.abort();
    this.#attached = null;
  }

  // Returns whether it could be sent.
  #send(method, params) {
    const picture = this.#picture();
    return (
      picture !== null &&
      this.#connection.notify(method, {
        subscription: picture.subscription,
        ...params,
      })
    );
  }

  // Without a picture nothing gets to the page.
  #tellUse() {
    if (this.#picture() !== null) {
      this.#onUse();
    }
  }

  // The person has clicked or typed, and there is no picture. If that is so because
  // the connection is lost, they are told of that.
  #missPicture() {
    if (this.#connection.state === "open") {
      const message = "There is no picture of the page.";
      this.#onFailed({
        subscription: null,
        code: "no-picture",
        message,
        lost: 1,
      });
    }
  }

  // With an answer, because T1000 can refuse a text for its length.
  async #sendText(method, text) {
    const picture = this.#picture();
    if (text === "") {
      return;
    }
    if (picture === null) {
      return this.#missPicture();
    }
    this.#tellUse();
    const { subscription } = picture;
    try {
      await this.#connection.call(method, { subscription, text });
    } catch ({ code, message }) {
      this.#onFailed({ subscription, code, message, lost: 1 });
    }
  }

  #sendPointer(action, place, more) {
    const picture = this.#picture();
    if (picture === null) {
      return false;
    }
    return this.#send("input.pointer", {
      action,
      picture: picture.picture,
      ...toPicture(place, this.#surface, picture),
      ...more,
    });
  }

  #onPointerDown(event) {
    if (event.pointerType !== "touch") {
      // The mouse may leave the picture while a button is down.
      this.#surface.setPointerCapture(event.pointerId);
    }
  }

  #onPointerMove(event) {
    // A finger that moves is not a mouse. A tap comes as a click.
    if (event.pointerType !== "touch") {
      this.#place = { clientX: event.clientX, clientY: event.clientY };
      this.#sendPointer("move", this.#place);
    }
  }

  // The buttons come from mouse events, which count the clicks.
  #onMouseDown(event) {
    event.preventDefault(); // It would take the keyboard away.
    this.#keyboard.focus({ preventScroll: true });
    const button = BUTTONS[event.button];
    if (button) {
      const clicks = clicksIn(event.detail);
      this.#place = { clientX: event.clientX, clientY: event.clientY };
      this.#tellUse();
      if (this.#sendPointer("down", this.#place, { button, clicks })) {
        this.#buttons.set(button, clicks);
      } else {
        this.#missPicture();
      }
    }
  }

  #onMouseUp(event) {
    event.preventDefault();
    this.#place = { clientX: event.clientX, clientY: event.clientY };
    this.#releaseButton(BUTTONS[event.button]);
  }

  #releaseButton(button) {
    const clicks = this.#buttons.get(button);
    if (this.#buttons.delete(button)) {
      this.#sendPointer("up", this.#place, { button, clicks });
    }
  }

  #onWheel(event) {
    if (event.ctrlKey) {
      return; // The person zooms the viewer.
    }
    event.preventDefault();
    const picture = this.#picture();
    if (picture !== null) {
      this.#send("input.wheel", {
        picture: picture.picture,
        ...toPicture(event, this.#surface, picture),
        ...wheelDistance(event, this.#surface, picture),
      });
    }
  }

  #onKeyDown(event) {
    if (useOfKey(event) !== "key") {
      return;
    }
    event.preventDefault();
    const { key, code } = event;
    if (!MODIFIERS.includes(key)) {
      this.#tellUse();
    }
    if (this.#send("input.key", { action: "down", key, code })) {
      this.#keys.set(code || key, { key, code });
    } else {
      this.#missPicture();
    }
  }

  #onKeyUp(event) {
    this.#releaseKey(event.code || event.key);
    if (event.key === "Meta") {
      // macOS does not tell when other keys go up while this one is down.
      this.#releaseKeys(({ key }) => !MODIFIERS.includes(key));
    }
  }

  // With the name it went down with: Shift may have gone up since.
  #releaseKey(id) {
    const held = this.#keys.get(id);
    if (this.#keys.delete(id)) {
      this.#send("input.key", { action: "up", ...held });
    }
  }

  // Text without a key: from a phone's keyboard, or a list of emoji.
  #onInput(event) {
    if (!event.isComposing) {
      if (event.inputType === "insertText" && event.data) {
        this.#sendText("input.text", event.data);
      }
      this.#keyboard.value = "";
    }
  }

  #onComposed(event) {
    this.#sendText("input.text", event.data);
    this.#keyboard.value = "";
  }

  #onPaste(event) {
    event.preventDefault();
    // T1000 presses Control+v for it, and nothing else may be held then.
    this.#releaseKeys(({ key }) => key !== "Control");
    this.#sendText("input.paste", event.clipboardData.getData("text/plain"));
  }

  #onMessage(method, { subscription, code, message, lost }) {
    if (method !== "input.failed") {
      return;
    }
    if (
      subscription === this.#picture()?.subscription &&
      code !== "page-changed"
    ) {
      this.#forgetHeld(); // Otherwise the new page still gets what is held.
    }
    this.#onFailed({ subscription, code, message, lost });
  }

  #releaseKeys(which) {
    for (const [id, held] of [...this.#keys]) {
      if (which(held)) {
        this.#releaseKey(id);
      }
    }
  }

  #releaseButtons() {
    for (const button of [...this.#buttons.keys()]) {
      this.#releaseButton(button);
    }
  }

  #releaseAll() {
    this.#releaseKeys(() => true);
    this.#releaseButtons();
  }

  #forgetHeld() {
    this.#keys.clear();
    this.#buttons.clear();
  }
}
