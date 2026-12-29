// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";

import { readAddress } from "../../viewer/address.js";
import {
  addressLines,
  addressTitle,
  certificateNote,
  wholeAddress,
} from "../../viewer/address_view.js";
import {
  LeavingKeys,
  limitsFor,
  paced,
  watchDensity,
} from "../../viewer/page_view.js";
import { describeDialog, textOfAnswer } from "../../viewer/dialog_view.js";
import { describeLogin } from "../../viewer/login_view.js";
import { Presses, isTyping } from "../../viewer/overlay.js";
import { readSuffixes } from "../../viewer/suffixes.js";
import { LIST } from "./suffix_list.mjs";

// Each line as text, with "~" before what only stands for something absent.
function lines(address) {
  return addressLines(readAddress(address, readSuffixes(LIST))).map(
    ({ label, name, text, absent }) =>
      `${label}: ${absent ? "~" : ""}${name}${text}`,
  );
}

test("gives every part of an address a line", () => {
  assert.deepEqual(
    lines("https://shop.lace.com/account?to=%2Fcheckout&step=2&c&d=#password"),
    [
      "scheme: https://",
      "host: shop.",
      "domain: lace.com",
      "port: ~443",
      "path: /account",
      "query: to=%2Fcheckout",
      ": step=2",
      ": c",
      ": d=",
      "fragment: password",
    ],
  );
});

test("says what an address does not have", () => {
  assert.deepEqual(lines("http://lace.com:8080"), [
    "scheme: http://",
    "host: ~none",
    "domain: lace.com",
    "port: 8080",
    "path: /",
    "query: ~none",
    "fragment: ~none",
  ]);
  const blank = lines("about:blank");
  assert.equal(blank[0], "scheme: about:");
  assert.equal(blank[3], "port: ~none");
});

test("shows empty parameters, and what it cannot take apart", () => {
  assert.deepEqual(lines("http://lace.com/?a&&b&").slice(5, 9), [
    "query: a",
    ": ~empty",
    ": b",
    ": ~empty",
  ]);
  assert.equal(lines("http://lace.com/?")[5], "query: ~none");
  assert.deepEqual(wholeAddress("a?b"), [
    { label: "address", name: "", text: "a?b", absent: false },
  ]);
});

test("says whether an address is only asked for", () => {
  assert.equal(addressTitle({ asked: false }), "Address");
  assert.equal(addressTitle(null), "Address");
  assert.equal(addressTitle({ asked: true }, false), "Last address asked for");
  assert.match(addressTitle({ asked: true }, true), /^Changing/);
});

test("says who has accepted the certificate of the page on the screen", () => {
  const note = (acceptedBy, asked = false, isChanging = false) =>
    certificateNote({ asked, acceptedBy }, isChanging);
  const rule = { rule: "*.home" };
  assert.equal(
    note(rule),
    "Certificate not trusted, accepted by the rule *.home",
  );
  assert.equal(
    note({ by: "claude #1", by_kind: "agent" }),
    "Certificate not trusted, accepted by an agent, claude #1",
  );
  assert.equal(
    note({ by: "viewer #2", by_kind: "person" }),
    "Certificate not trusted, accepted by a person, viewer #2",
  );
  assert.equal(
    note({}),
    "Certificate not trusted, accepted earlier in this session",
  );
  assert.equal(note(null), "");
  assert.equal(note(rule, true), "");
  assert.equal(note(rule, false, true), "");
  assert.equal(certificateNote(null, false), "");
});

test("says whose words are in a dialog, and what one can answer", () => {
  const origin = "https://shop.example";
  const show = (kind) => describeDialog({ kind, text: "<b>Hi</b>", origin });
  assert.deepEqual(show("alert"), {
    title: "https://shop.example says",
    text: "<b>Hi</b>",
    hasField: false,
    yes: "OK",
    no: null,
  });
  assert.equal(show("confirm").no, "Cancel");
  assert.equal(show("prompt").hasField, true);
  assert.equal(show("leave").title, "https://shop.example asks");
  assert.match(show("leave").text, /^Leave this page\?/);
  assert.equal(show("leave").no, "Stay");
});

test("sends what was typed only with a yes to a prompt", () => {
  assert.equal(textOfAnswer({ kind: "prompt" }, true, "Bob"), "Bob");
  assert.equal(textOfAnswer({ kind: "prompt" }, false, "Bob"), null);
  assert.equal(textOfAnswer({ kind: "confirm" }, true, ""), null);
  // Perhaps the viewer has only the start of it.
  assert.equal(textOfAnswer({ kind: "prompt" }, true, "Ann...", "Ann..."), null);
  assert.equal(textOfAnswer({ kind: "prompt" }, true, "", "Ann..."), "");
});

test("takes a click only for what was there at the press", () => {
  const presses = new Presses();
  presses.press("d-1");
  assert.equal(presses.isMeant("d-1", 1), true);
  presses.press("d-1");
  assert.equal(presses.isMeant("d-2", 1), false);
  assert.equal(presses.isMeant("d-2", 0), true, "by a program");
  presses.press("d-2");
  assert.equal(presses.isMeant("d-2", 2), false, "a double-click");
  presses.press("d-1", "key Enter");
  presses.release("key Enter")(); // It ended without a click.
  assert.equal(presses.isMeant("d-2", 0), true);
});

test("forgets a press only when that one has ended", () => {
  const presses = new Presses();
  presses.press("d-1", "pointer 1");
  presses.release("key ShiftLeft")();
  assert.equal(presses.isMeant("d-2", 1), false, "the button is still down");
  presses.press("d-1", "pointer 1");
  const forget = presses.release("pointer 1");
  presses.press("d-1", "pointer 1");
  forget();
  assert.equal(presses.isMeant("d-2", 1), false, "there is a newer one");
});

test("says who wants a password, and whether others can read it", () => {
  const login = { origin: "http://nas.home", realm: "<b>Files</b>" };
  assert.deepEqual(describeLogin({ ...login, unencrypted: true }), {
    title: "http://nas.home wants a user name and a password",
    text: 'It calls this place "<b>Files</b>".',
    warning:
      "This connection is not encrypted: others in the network can read the " +
      "password.",
  });
  const other = describeLogin({ ...login, realm: "", unencrypted: false });
  assert.equal(other.text, "");
  assert.equal(other.warning, "");
});

test("knows a key that was meant for the page", () => {
  const press = (key, more) => isTyping({ key, ...more });
  assert.equal(press("a"), true);
  assert.equal(press(" "), true);
  assert.equal(press("Backspace"), true);
  assert.equal(press("Delete"), true);
  assert.equal(press("Backspace", { altKey: true }), false);
  for (const key of ["Tab", "Shift", "Enter", "Escape"]) {
    assert.equal(press(key), false, key);
  }
  assert.equal(press("r", { ctrlKey: true }), false);
});

test("shows a user name that fakes a host", () => {
  assert.deepEqual(lines("https://bank.com@evil.de/").slice(1, 4), [
    "user: bank.com",
    "host: ~none",
    "domain: evil.de",
  ]);
});

// Presses and lets go of keys: "+Alt -Alt". Returns how often that was it.
function leaves(keys) {
  const leaving = new LeavingKeys();
  return keys.split(" ").filter((step) => {
    const event = { code: step.slice(1) };
    return step[0] === "+" ? leaving.press(event) : leaving.release(event);
  }).length;
}

test("knows the keys that leave the page", () => {
  const down = "+ControlLeft +AltLeft +ShiftLeft";
  assert.equal(leaves(`${down} -ShiftLeft -AltLeft -ControlLeft`), 1);
  assert.equal(leaves(`${down} -ControlLeft -ShiftLeft -AltLeft`), 1);
  assert.equal(
    leaves(
      "+ShiftRight +ShiftRight +ControlLeft +AltLeft " +
        "-AltLeft -ControlLeft -ShiftRight",
    ),
    1,
  );
  // Not all of them, or a shortcut of the page.
  assert.equal(leaves("+ControlLeft +AltLeft -AltLeft -ControlLeft"), 0);
  assert.equal(
    leaves(`${down} +KeyT -KeyT -ShiftLeft -AltLeft -ControlLeft`),
    0,
  );
  // What was before does not count.
  assert.equal(
    leaves(`+KeyT -KeyT ${down} -ShiftLeft -AltLeft -ControlLeft`),
    1,
  );
});

test("forgets the keys when the page has lost the keyboard", () => {
  const leaving = new LeavingKeys();
  leaving.press({ code: "KeyA" });
  leaving.forget();
  for (const code of ["ControlLeft", "AltLeft", "ShiftLeft"]) {
    leaving.press({ code });
  }
  assert.equal(leaving.release({ code: "AltLeft" }), false);
  assert.equal(leaving.release({ code: "ShiftLeft" }), false);
  assert.equal(leaving.release({ code: "ControlLeft" }), true);
});

test("wants a picture as large as it is on the screen", () => {
  assert.deepEqual(limitsFor(884, 552.5, 1), { maxWidth: 884, maxHeight: 553 });
  assert.deepEqual(limitsFor(884, 552, 1.5), {
    maxWidth: 1326,
    maxHeight: 828,
  });
  assert.deepEqual(limitsFor(0, 0, 2), { maxWidth: 1, maxHeight: 1 });
});

test("acts at once, and then on the newest after a pause", (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const heard = [];
  const act = paced((value) => heard.push(value), 100);
  act(1);
  act(2);
  act(3);
  assert.deepEqual(heard, [1]);
  t.mock.timers.tick(100);
  assert.deepEqual(heard, [1, 3]);
  t.mock.timers.tick(99);
  act(undefined);
  assert.deepEqual(heard, [1, 3]);
  t.mock.timers.tick(1);
  assert.deepEqual(heard, [1, 3, undefined]);
  t.mock.timers.tick(100);
  act(4);
  assert.deepEqual(heard, [1, 3, undefined, 4]);
});

test("hears of every screen with other pixels", (t) => {
  const queries = [];
  t.after(() => {
    delete globalThis.matchMedia;
    delete globalThis.devicePixelRatio;
  });
  globalThis.matchMedia = (text) => {
    queries.push(Object.assign(new EventTarget(), { text }));
    return queries.at(-1);
  };
  let times = 0;
  const change = (density) => {
    globalThis.devicePixelRatio = density;
    for (const query of [...queries]) {
      query.dispatchEvent(new Event("change"));
    }
  };
  globalThis.devicePixelRatio = 1;
  watchDensity(() => ++times);
  change(1.5);
  assert.equal(times, 1);
  change(2);
  assert.equal(times, 2);
  assert.deepEqual(
    queries.map(({ text }) => text),
    ["(resolution: 1dppx)", "(resolution: 1.5dppx)", "(resolution: 2dppx)"],
  );
});
