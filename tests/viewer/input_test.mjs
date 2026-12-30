// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";

import {
  PersonInput,
  clicksIn,
  toPicture,
  useOfKey,
  wheelDistance,
} from "../../viewer/input.js";
import { FakeConnection, settle } from "./fake_connection.mjs";

// 640x400 pixels of a picture at 320x200, with a border of 5.
const PICTURE = { subscription: 3, picture: 9, width: 640, height: 400 };
const BOX = {
  offsetWidth: 330,
  offsetHeight: 210,
  clientWidth: 320,
  clientHeight: 200,
  clientLeft: 5,
  clientTop: 5,
  getBoundingClientRect: () => ({ left: 95, top: 45, width: 330, height: 210 }),
};
const HERE = { clientX: 110, clientY: 70 };
const THERE = { x: 20, y: 40 }; // The same on the picture.

class Person {
  connection = new FakeConnection();
  shown = PICTURE;
  failures = [];
  captured = [];
  uses = []; // How much had been sent by then, for each.

  constructor() {
    this.surface = Object.assign(new EventTarget(), BOX, {
      setPointerCapture: (id) => this.captured.push(id),
    });
    this.keyboard = Object.assign(new EventTarget(), {
      value: "",
      focused: 0,
      focus() {
        ++this.focused;
      },
    });
    this.input = new PersonInput({
      connection: this.connection,
      surface: this.surface,
      keyboard: this.keyboard,
      picture: () => this.shown,
      onFailed: (failure) => this.failures.push(failure),
      onUse: () => this.uses.push(this.connection.sent.length),
    });
    this.input.attach();
  }

  // Returns whether the browser goes on with it.
  fire(target, type, details) {
    const event = new Event(type, { cancelable: true });
    return target.dispatchEvent(Object.assign(event, details));
  }

  mouse(type, details) {
    const all = { button: 0, detail: 0, pointerType: "mouse", ...HERE };
    return this.fire(this.surface, type, { ...all, ...details });
  }

  key(type, key, code, details) {
    const all = { ctrlKey: false, altKey: false, metaKey: false, key, code };
    return this.fire(this.keyboard, type, {
      shiftKey: false,
      ...all,
      ...details,
    });
  }

  // What was sent since the last look, each in one line.
  sent() {
    return this.connection.takeSent().map(([method, params]) => {
      const { subscription, ...rest } = params;
      assert.equal(subscription, 3);
      return [method.replace("input.", ""), ...Object.values(rest)].join(" ");
    });
  }
}

test("finds the place on the picture at any size", () => {
  assert.deepEqual(toPicture(HERE, BOX, PICTURE), THERE);
  assert.deepEqual(
    toPicture({ clientX: 100.5, clientY: 249.5 }, BOX, PICTURE),
    { x: 1, y: 399 },
  );
  // The same element, made half as large by a CSS transform.
  const small = {
    ...BOX,
    getBoundingClientRect: () => ({ left: 0, top: 0, width: 165, height: 105 }),
  };
  assert.deepEqual(toPicture({ clientX: 7.5, clientY: 12.5 }, small, PICTURE), {
    x: 20,
    y: 40,
  });
});

test("measures a wheel in pixels, lines and pages", () => {
  const turn = { deltaX: 1, deltaY: -2 };
  const distance = (deltaMode) =>
    wheelDistance({ ...turn, deltaMode }, BOX, PICTURE);
  assert.deepEqual(distance(0), { right: 2, down: -4 });
  assert.deepEqual(distance(1), { right: 32, down: -64 });
  assert.deepEqual(distance(2), { right: 640, down: -800 });
});

test("counts clicks up to three", () => {
  assert.deepEqual([0, 1, 2, 3, 4, 5].map(clicksIn), [1, 1, 2, 3, 1, 2]);
});

test("knows what a key is for", () => {
  const none = { ctrlKey: false, altKey: false, metaKey: false };
  const use = (key, held = {}) =>
    useOfKey({ ...none, shiftKey: false, isComposing: false, key, ...held });
  assert.equal(use("v"), "key");
  assert.equal(use("v", { ctrlKey: true }), "paste");
  assert.equal(use("V", { ctrlKey: true, shiftKey: true }), "paste");
  assert.equal(use("v", { metaKey: true }), "paste");
  assert.equal(use("Insert", { shiftKey: true }), "paste");
  assert.equal(use("Insert"), "key");
  assert.equal(use("Insert", { ctrlKey: true }), "key"); // Copies.
  // AltGr on Windows: a character of some layouts.
  assert.equal(use("v", { ctrlKey: true, altKey: true }), "key");
  assert.equal(use("a", { isComposing: true }), "text");
  assert.equal(use("Dead"), "text");
  assert.equal(use("Process"), "text");
  assert.equal(use("Unidentified"), "text");
});

test("passes on the mouse", () => {
  const person = new Person();
  person.mouse("pointermove");
  person.mouse("pointerdown", { pointerId: 7 });
  assert.equal(person.mouse("mousedown", { detail: 2 }), false);
  assert.equal(person.mouse("mouseup", { detail: 2, clientX: 111 }), false);
  assert.deepEqual(person.sent(), [
    "pointer move 9 20 40",
    "pointer down 9 20 40 left 2",
    "pointer up 9 22 40 left 2",
  ]);
  assert.deepEqual(person.captured, [7]);
  assert.equal(person.keyboard.focused, 1);
});

test("knows the buttons", () => {
  const person = new Person();
  for (const button of [1, 2, 3]) {
    person.mouse("mousedown", { button, detail: 1 });
    person.mouse("mouseup", { button, detail: 1 });
  }
  assert.equal(person.mouse("contextmenu"), false);
  assert.deepEqual(person.sent(), [
    "pointer down 9 20 40 middle 1",
    "pointer up 9 20 40 middle 1",
    "pointer down 9 20 40 right 1",
    "pointer up 9 20 40 right 1",
  ]);
});

test("takes a tap for a click, and a moving finger for nothing", () => {
  const person = new Person();
  person.mouse("pointerdown", { pointerType: "touch" });
  person.mouse("pointermove", { pointerType: "touch" });
  person.mouse("mousedown", { detail: 1 });
  person.mouse("mouseup", { detail: 1 });
  assert.deepEqual(person.sent(), [
    "pointer down 9 20 40 left 1",
    "pointer up 9 20 40 left 1",
  ]);
  assert.deepEqual(person.captured, []);
});

test("lets go of a button once when the browser takes the mouse away", () => {
  for (const type of ["pointercancel", "lostpointercapture"]) {
    const person = new Person();
    person.mouse("mousedown", { detail: 1 });
    person.mouse("pointermove", { clientX: 120 });
    person.sent();
    person.mouse(type);
    person.mouse("mouseup", { detail: 1 });
    assert.deepEqual(person.sent(), ["pointer up 9 40 40 left 1"]);
  }
});

test("passes on the wheel, but not the zoom of the viewer", () => {
  const person = new Person();
  const turn = { deltaMode: 0, deltaX: 0, deltaY: 50 };
  assert.equal(person.mouse("wheel", { ...turn, ctrlKey: false }), false);
  assert.equal(person.mouse("wheel", { ...turn, ctrlKey: true }), true);
  assert.deepEqual(person.sent(), ["wheel 9 20 40 0 100"]);
});

test("passes on keys by name and place", () => {
  const person = new Person();
  assert.equal(person.key("keydown", "Shift", "ShiftLeft"), false);
  person.key("keydown", "Z", "KeyY");
  person.key("keydown", "Z", "KeyY"); // It repeats.
  person.key("keyup", "Shift", "ShiftLeft");
  person.key("keyup", "z", "KeyY");
  person.key("keyup", "Enter", "Enter"); // It went down somewhere else.
  assert.deepEqual(person.sent(), [
    "key down Shift ShiftLeft",
    "key down Z KeyY",
    "key down Z KeyY",
    "key up Shift ShiftLeft",
    "key up Z KeyY",
  ]);
});

test("lets go of everything when it loses the keyboard", () => {
  const person = new Person();
  person.key("keydown", "Control", "ControlLeft");
  person.key("keydown", "a", "KeyA");
  person.mouse("mousedown", { detail: 1 });
  person.sent();
  person.fire(person.keyboard, "blur");
  assert.deepEqual(person.sent(), [
    "key up Control ControlLeft",
    "key up a KeyA",
    "pointer up 9 20 40 left 1",
  ]);
  person.key("keyup", "a", "KeyA");
  assert.deepEqual(person.sent(), []);
});

test("lets go of other keys together with the command key of a Mac", () => {
  const person = new Person();
  person.key("keydown", "Meta", "MetaLeft");
  person.key("keydown", "Shift", "ShiftLeft");
  person.key("keydown", "z", "KeyZ");
  person.sent();
  person.key("keyup", "Meta", "MetaLeft");
  assert.deepEqual(person.sent(), ["key up Meta MetaLeft", "key up z KeyZ"]);
});

test("passes on what an input method has composed", () => {
  const person = new Person();
  const composing = { isComposing: true };
  assert.equal(person.key("keydown", "Process", "KeyN"), true);
  person.keyboard.value = "\u306b";
  person.fire(person.keyboard, "input", {
    ...composing,
    inputType: "insertCompositionText",
    data: "\u306b",
  });
  assert.equal(person.keyboard.value, "\u306b"); // Still at work.
  person.key("keydown", "Enter", "Enter", composing);
  person.key("keyup", "Enter", "Enter");
  person.fire(person.keyboard, "compositionend", { data: "\u65e5\u672c" });
  assert.deepEqual(person.sent(), ["text \u65e5\u672c"]);
  assert.equal(person.keyboard.value, "");
  // It was called off.
  person.fire(person.keyboard, "compositionend", { data: "" });
  assert.deepEqual(person.sent(), []);
});

test("passes on text that comes without a key", () => {
  const person = new Person();
  person.keyboard.value = "\u{1f600}";
  const event = { isComposing: false, inputType: "insertText" };
  person.fire(person.keyboard, "input", { ...event, data: "\u{1f600}" });
  assert.deepEqual(person.sent(), ["text \u{1f600}"]);
  assert.equal(person.keyboard.value, "");
});

test("passes on a paste instead of its keys", () => {
  const person = new Person();
  const paste = (text) =>
    person.fire(person.keyboard, "paste", {
      clipboardData: { getData: (type) => (type === "text/plain" ? text : "") },
    });
  person.key("keydown", "Control", "ControlLeft");
  person.key("keydown", "Shift", "ShiftLeft");
  assert.equal(
    person.key("keydown", "V", "KeyV", { ctrlKey: true, shiftKey: true }),
    true,
  );
  assert.equal(paste("two\nlines"), false);
  person.key("keyup", "V", "KeyV");
  person.key("keyup", "Shift", "ShiftLeft");
  person.key("keyup", "Control", "ControlLeft");
  assert.deepEqual(person.sent(), [
    "key down Control ControlLeft",
    "key down Shift ShiftLeft",
    "key up Shift ShiftLeft",
    "paste two\nlines",
    "key up Control ControlLeft",
  ]);
  paste(""); // Only a picture in the clipboard.
  assert.deepEqual(person.sent(), []);
});

test("tells of a use before anything of it is sent", () => {
  const person = new Person();
  const uses = (act) => {
    person.connection.takeSent();
    person.uses.length = 0;
    act();
    assert.ok(person.connection.sent.length > 0);
    return person.uses;
  };
  assert.deepEqual(
    uses(() => {
      person.mouse("mousedown", { detail: 1 });
      person.mouse("mouseup", { detail: 1 });
    }),
    [0],
  );
  assert.deepEqual(
    uses(() => {
      person.key("keydown", "a", "KeyA");
      person.key("keyup", "a", "KeyA");
    }),
    [0],
  );
  const composed = { data: "\u00e9" };
  assert.deepEqual(
    uses(() => person.fire(person.keyboard, "compositionend", composed)),
    [0],
  );
  const text = { inputType: "insertText", data: "x", isComposing: false };
  assert.deepEqual(
    uses(() => person.fire(person.keyboard, "input", text)),
    [0],
  );
  const clipboardData = { getData: () => "pasted" };
  assert.deepEqual(
    uses(() => person.fire(person.keyboard, "paste", { clipboardData })),
    [0],
  );
});

test("does not take looking around for a use", () => {
  const person = new Person();
  person.mouse("pointermove");
  const turn = { deltaX: 0, deltaY: 1, deltaMode: 0, ctrlKey: false };
  person.fire(person.surface, "wheel", { ...HERE, ...turn });
  // Also how the keyboard leaves the page.
  for (const type of ["keydown", "keyup"]) {
    person.key(type, "Control", "ControlLeft");
    person.key(type, "Alt", "AltLeft");
    person.key(type, "Shift", "ShiftLeft");
  }
  assert.equal(person.connection.takeSent().length, 8);
  // Nothing of these reaches the page.
  person.fire(person.keyboard, "paste", {
    clipboardData: { getData: () => "" },
  });
  person.shown = null;
  person.mouse("mousedown", { detail: 1 });
  person.key("keydown", "a", "KeyA");
  assert.deepEqual(person.connection.takeSent(), []);
  assert.deepEqual(person.uses, []);
});

test("sends nothing without a picture", () => {
  const person = new Person();
  person.shown = null;
  person.mouse("pointermove");
  person.mouse("mousedown", { detail: 1 });
  person.mouse("wheel", { deltaMode: 0, deltaX: 0, deltaY: 1 });
  person.key("keydown", "a", "KeyA");
  person.fire(person.keyboard, "compositionend", { data: "a" });
  // The click, the key and the text.
  assert.deepEqual(
    person.failures.map(({ subscription, code }) => [subscription, code]),
    Array(3).fill([null, "no-picture"]),
  );
  person.shown = PICTURE;
  person.mouse("mouseup", { detail: 1 });
  person.key("keyup", "a", "KeyA");
  assert.deepEqual(person.sent(), []);
});

test("says what did not reach the page", async () => {
  const person = new Person();
  person.key("keydown", "a", "KeyA");
  person.sent();
  const failed = { code: "no-answer", message: "Busy.", lost: 4 };
  person.connection.tell("message", "pictures.ended", { subscription: 3 });
  person.connection.tell("message", "input.failed", {
    subscription: 3,
    ...failed,
  });
  assert.deepEqual(person.failures, [{ subscription: 3, ...failed }]);
  person.key("keyup", "a", "KeyA"); // T1000 has let go of it already.
  assert.deepEqual(person.sent(), []);

  person.fire(person.keyboard, "compositionend", { data: "a" });
  await person.connection.refuse("input.text", "bad-parameters");
  assert.deepEqual(person.failures[1], {
    subscription: 3,
    code: "bad-parameters",
    message: "It is bad-parameters.",
    lost: 1,
  });
});

test("also says so when the person is somewhere else by then", async () => {
  const person = new Person();
  person.fire(person.keyboard, "compositionend", { data: "a" });
  person.input.detach();
  person.shown = { ...PICTURE, subscription: 5 };
  person.input.attach();
  person.key("keydown", "Shift", "ShiftLeft");
  person.connection.takeSent();
  const failed = { code: "no-answer", message: "Busy.", lost: 1 };
  person.connection.tell("message", "input.failed", {
    subscription: 3,
    ...failed,
  });
  await person.connection.refuse("input.text", "no-answer");
  assert.deepEqual(
    person.failures.map(({ subscription }) => subscription),
    [3, 3],
  );
  // What is held here has nothing to do with it.
  person.input.detach();
  const [[, { action, key }]] = person.connection.takeSent();
  assert.deepEqual([action, key], ["up", "Shift"]);
});

test("goes on holding when only the page has changed", () => {
  const person = new Person();
  person.key("keydown", "Shift", "ShiftLeft");
  person.sent();
  person.connection.tell("message", "input.failed", {
    subscription: 3,
    code: "page-changed",
    message: "Gone.",
    lost: 1,
  });
  assert.equal(person.failures.length, 1);
  person.key("keyup", "Shift", "ShiftLeft");
  assert.deepEqual(person.sent(), ["key up Shift ShiftLeft"]);
});

test("does not complain about a picture without a connection", async () => {
  const person = new Person();
  person.shown = null;
  await person.connection.change("lost");
  person.mouse("mousedown", { detail: 1 });
  person.key("keydown", "a", "KeyA");
  assert.deepEqual(person.failures, []);
});

test("holds nothing any more after the connection was lost", async () => {
  const person = new Person();
  person.key("keydown", "a", "KeyA");
  person.sent();
  await person.connection.change("lost");
  await person.connection.change("open");
  person.fire(person.keyboard, "blur");
  assert.deepEqual(person.sent(), []);
});

test("lets go and stops when it is detached", async () => {
  const person = new Person();
  person.key("keydown", "a", "KeyA");
  person.sent();
  person.input.detach();
  person.input.detach();
  assert.deepEqual(person.sent(), ["key up a KeyA"]);
  assert.equal(person.key("keydown", "b", "KeyB"), true);
  assert.equal(person.mouse("wheel", { deltaMode: 0 }), true);
  assert.deepEqual(person.sent(), []);
  person.input.attach();
  person.input.attach();
  person.key("keydown", "b", "KeyB");
  assert.deepEqual(person.sent(), ["key down b KeyB"]);
  await settle();
});
