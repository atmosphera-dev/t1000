// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";

import { readAddress } from "../../viewer/address.js";
import { addressLines } from "../../viewer/address_view.js";
import { LeavingKeys, limitsFor } from "../../viewer/page_view.js";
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
