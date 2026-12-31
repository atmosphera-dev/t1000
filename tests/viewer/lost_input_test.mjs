// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";

import { LostInput, describeLostInput } from "../../viewer/lost_input.js";

const BUSY = { code: "no-answer", message: "Read the page." };
const GIVE = "control.give";

test("speaks to people, and not to agents", () => {
  const text = (code) => describeLostInput({ code, message: "Too long." });
  assert.match(text("page-changed"), /^The page changed/);
  assert.match(text("blindfold-changed"), /^Somebody turned/);
  assert.match(text("dialog-open"), /^The page opened a dialog/);
  assert.match(text("login-needed"), /^The page wanted a login/);
  assert.match(text("not-in-control"), /^You did not have control/);
  for (const code of ["unknown-subscription", "no-picture", "closed"]) {
    assert.match(text(code), /^The page was not there/);
  }
  for (const code of ["no-answer", "no-page", "refused"]) {
    assert.match(text(code), /^The page did not take/);
  }
  assert.match(text("bad-parameters"), /: Too long\.$/);
});

test("stops the first try after something was lost", () => {
  const lost = new LostInput();
  assert.equal(lost.mayDo(GIVE, "s"), true);
  assert.equal(lost.textFor("s"), "");
  lost.note("s", BUSY);
  assert.equal(lost.textFor("s"), describeLostInput(BUSY));
  assert.equal(lost.mayDo(GIVE, "s"), false);
  assert.match(
    lost.textFor("s"),
    /^You still have control\. The page did not take/,
  );
  assert.match(lost.textFor("s"), /press "Give control" once more\.$/);
  assert.equal(lost.mayDo(GIVE, "s"), true);
});

test("stops again if more was lost since", () => {
  const lost = new LostInput();
  lost.note("s", BUSY);
  lost.mayDo(GIVE, "s");
  lost.note("s", { code: "page-changed", message: "" });
  assert.match(lost.textFor("s"), /^The page changed/);
  assert.equal(lost.mayDo(GIVE, "s"), false);
});

test("takes each way to let agents see for itself", () => {
  const lost = new LostInput();
  lost.note("s", BUSY);
  assert.equal(lost.mayDo(GIVE, "s"), false);
  assert.equal(lost.mayDo("blindfold.off", "s"), false);
  assert.match(lost.textFor("s"), /^The blindfold is still on\./);
  assert.equal(lost.mayDo("blindfold.off", "s"), true);
});

test("keeps sessions apart, and forgets", () => {
  const lost = new LostInput();
  lost.note("s", BUSY);
  assert.equal(lost.mayDo(GIVE, "other"), true);
  assert.equal(lost.textFor("other"), "");
  lost.forget("s");
  assert.equal(lost.mayDo(GIVE, "s"), true);
  assert.equal(lost.textFor("s"), "");
});
