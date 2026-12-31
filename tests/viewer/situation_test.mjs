// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";

import {
  chooseEntry,
  describeSituation,
  isAddressChanging,
  isAnswering,
  labelOf,
  listEntries,
  mayAct,
  needsControl,
  requestElsewhere,
  shownLogin,
  takesInput,
  titleOf,
  visibleSessions,
  wasLoginWrong,
} from "../../viewer/situation.js";

const TAB = { tab: "t1", title: "Sign in", crashed: false };
const SESSION = {
  session: "s1",
  name: "Order boots",
  blindfold: false,
  control: null,
  hasWithdrawn: false,
  tabs: [TAB],
};
const WAITING = { reason: "Log in.", holder: null, isMine: false };
const MINE = { ...WAITING, holder: "viewer #1", isMine: true };
const OTHER = { ...WAITING, holder: "viewer #2" };
const EMPTY = { session: "s2", name: "", control: null, tabs: [] };

const STATE = {
  connection: "open",
  problem: null,
  isKnown: true,
  sessions: [SESSION],
  pending: [],
};

function describe(session, state) {
  const [entry] = listEntries([{ ...SESSION, ...session }]);
  return describeSituation({ ...STATE, ...state }, entry);
}

test("gives no input to a page that waits for an answer", () => {
  const takes = (dialog) => {
    const [entry] = listEntries([
      { ...SESSION, control: MINE, tabs: [{ ...TAB, dialog }] },
    ]);
    return takesInput(describeSituation(STATE, entry), entry);
  };
  assert.equal(takes(null), true);
  assert.equal(takes({ dialog: "d-1" }), false);
});

test("shows nothing from before after a refusal", () => {
  const { sessions } = STATE;
  assert.equal(visibleSessions({ connection: "lost", sessions }), sessions);
  assert.deepEqual(visibleSessions({ connection: "refused", sessions }), []);
});

test("lists every tab, and sessions without one", () => {
  const two = { ...SESSION, tabs: [TAB, { ...TAB, tab: "t2", title: "" }] };
  const entries = listEntries([two, EMPTY]);
  assert.deepEqual(
    entries.map((entry) => [entry.id, labelOf(entry, null)]),
    [
      ["t1", "Order boots / Sign in"],
      ["t2", "Order boots / New page"],
      ["s2", "Session without a name / no page"],
    ],
  );
  const [asking] = listEntries([{ ...SESSION, control: WAITING }]);
  assert.equal(
    labelOf(asking, entries[2]),
    "Order boots / Sign in (asks for help)",
  );
  assert.equal(labelOf(asking, asking), "Order boots / Sign in");
});

test("goes on showing what is shown", () => {
  const make = (session, control, ...tabs) => ({
    session,
    control,
    tabs: tabs.map((tab) => ({ tab })),
  });
  const entries = listEntries([
    make("a", null, "a1"),
    make("b", WAITING, "b1", "b2"),
    make("c", OTHER, "c1", "c2"),
  ]);
  const chosen = (wish) => chooseEntry(entries, wish)?.id;
  assert.equal(chosen({ id: "c2", session: "c" }), "c2");
  assert.equal(chosen({ id: "gone", session: "c" }), "c1");
  // Where help is wanted, if there is nothing to go on with.
  assert.equal(chosen({ id: "gone", session: "gone" }), "b1");
  assert.equal(chosen(undefined), "b1");
  assert.equal(chooseEntry(entries.slice(3), undefined).id, "c1");
  assert.equal(chooseEntry([], { id: "a1" }), null);
});

test("says in the title who asks for help", () => {
  assert.equal(titleOf([]), "T1000");
  assert.equal(titleOf([{ ...SESSION, control: MINE }]), "T1000");
  const asking = { ...SESSION, control: WAITING };
  assert.equal(titleOf([EMPTY, asking]), "Help: Order boots - T1000");
});

test("tells of requests in other sessions", () => {
  const sessions = [
    { ...SESSION, control: WAITING },
    { ...EMPTY, control: WAITING },
    { ...EMPTY, session: "s3", name: "Third", control: MINE },
  ];
  assert.equal(
    requestElsewhere(sessions, "s1"),
    "Help is wanted in: Session without a name",
  );
  assert.equal(requestElsewhere(sessions.slice(0, 1), "s1"), "");
});

test("describes the connection", () => {
  const kind = (state) => {
    const all = { ...STATE, isKnown: false, sessions: [], ...state };
    const { kind, showsCommand } = describeSituation(all, null);
    return [kind, showsCommand];
  };
  assert.deepEqual(kind({ connection: "connecting" }), ["connecting", false]);
  assert.deepEqual(kind({ connection: "open" }), ["connecting", false]);
  assert.deepEqual(kind({ connection: "lost" }), ["lost", false]);
  // Back, but T1000 has not told yet what there is now.
  assert.deepEqual(kind({ connection: "open", sessions: [SESSION] }), [
    "lost",
    false,
  ]);
  const refused = (code, message) => ({
    connection: "refused",
    problem: { code, message },
  });
  assert.deepEqual(kind(refused("wrong-token")), ["refused", true]);
  assert.deepEqual(kind(refused("unsupported-version")), ["refused", false]);
  assert.equal(
    describeSituation(
      { ...STATE, isKnown: false, ...refused("unsupported-version", "Old.") },
      null,
    ).text,
    "Old.",
  );
  assert.equal(describeSituation(STATE, null).kind, "empty");
});

test("describes who has control", () => {
  assert.deepEqual(describe({}), {
    kind: "watching",
    title: "The agent has control",
    text: "You are watching. To click or type, take control.",
    reason: "",
    showsCommand: false,
    action: "take",
    blindfold: null,
    isActing: false,
    isTurning: false,
  });
  const asked = describe({ control: WAITING });
  assert.deepEqual(
    [asked.kind, asked.title, asked.reason, asked.action, asked.blindfold],
    ["asked", "The agent needs your help", "Log in.", "take", null],
  );
  const mine = describe({ control: MINE });
  assert.deepEqual(
    [mine.kind, mine.title, mine.reason, mine.action, mine.blindfold],
    ["control", "You have control", "Log in.", "give", false],
  );
  assert.equal(mine.text, "The agent waits and can see the page.");
  assert.equal(describe({ control: { ...MINE, reason: "" } }).reason, "");
  const other = describe({ control: OTHER });
  assert.deepEqual(
    [other.kind, other.title, other.text, other.reason, other.action],
    ["other", "Somebody else has control", "You are watching.", "", null],
  );
  const withdrawn = describe({ hasWithdrawn: true });
  assert.equal(withdrawn.title, "The agent has control");
  assert.match(withdrawn.text, /^It withdrew its request/);
});

test("points out the button to those who use the page without control", () => {
  const needs = (session, pending = []) =>
    needsControl(describe(session, { pending }));
  assert.equal(needs({}), true);
  assert.equal(needs({ control: WAITING }), true);
  assert.equal(needs({ control: MINE }), false);
  assert.equal(needs({ control: OTHER }), false, "there is no button");
  const pending = [{ method: "control.take", session: "s1" }];
  assert.equal(needs({}, pending), false, "it is on its way");
});

test("offers no clicks on a page that has crashed", () => {
  const tabs = [{ ...TAB, crashed: true }];
  assert.match(describe({ tabs }).text, /^Its page has crashed/);
  assert.equal(describe({ tabs, control: MINE }).action, "give");
});

test("says that a page did not load", () => {
  const tabs = [{ ...TAB, loadError: -105 }];
  assert.match(describe({ tabs }).text, /^The last address did not load/);
});

test("offers the blindfold only to the person in control", () => {
  const mine = describe({ control: MINE, blindfold: true });
  assert.equal(mine.blindfold, true);
  assert.equal(
    mine.text,
    "The agent waits and sees nothing until you give control.",
  );
  for (const more of [{}, { hasWithdrawn: true }]) {
    const left = describe({ ...more, blindfold: true });
    assert.equal(left.blindfold, null);
    assert.match(left.text, /sees nothing .* take control and give it back\.$/);
  }
});

test("is busy only with what has not happened yet", () => {
  const busy = (session, method, of = "s1") => {
    const pending = [{ method, session: of }];
    const { isActing, isTurning } = describe(session, { pending });
    return [isActing, isTurning];
  };
  const blindfold = true;
  assert.deepEqual(busy({}, "control.take"), [true, false]);
  assert.deepEqual(busy({ control: WAITING }, "control.take"), [true, false]);
  assert.deepEqual(busy({ control: MINE }, "control.give"), [true, false]);
  assert.deepEqual(busy({ control: OTHER }, "control.take"), [false, false]);
  assert.deepEqual(busy({ control: MINE }, "blindfold.on"), [false, true]);
  assert.deepEqual(busy({ control: MINE, blindfold }, "blindfold.off"), [
    false,
    true,
  ]);
  assert.deepEqual(busy({ control: MINE }, "control.give", "s2"), [
    false,
    false,
  ]);
  // The event has come before the answer. The next press counts.
  assert.deepEqual(busy({ control: MINE }, "control.take"), [false, false]);
  assert.deepEqual(busy({ control: MINE, blindfold }, "blindfold.on"), [
    false,
    false,
  ]);
  assert.deepEqual(busy({ control: MINE }, "blindfold.off"), [false, false]);
});

test("knows when the address may not be that of the page", () => {
  const isChanging = (document, picture, isBehind = false) =>
    isAddressChanging({ isBehind }, { ...TAB, document }, picture);
  assert.equal(isChanging(7, { document: 7 }), false);
  assert.equal(isChanging(7, { document: 6 }), true);
  assert.equal(isChanging(7, { document: 8 }), true);
  assert.equal(isChanging(null, { document: 7 }), true);
  assert.equal(isChanging(7, null), false);
  assert.equal(isChanging(7, { document: 7 }, true), true);
  assert.equal(isChanging(7, null, true), true);
});

test("shows a login until the person cancels that", () => {
  const login = { login: "l-1", origin: "http://a", realm: "" };
  const tab = { ...TAB, login };
  const [entry] = listEntries([{ ...SESSION, control: MINE, tabs: [tab] }]);
  const situation = describeSituation(STATE, entry);
  assert.equal(shownLogin(null, null), null);
  assert.equal(shownLogin({ ...TAB, login: null }, null), null);
  assert.equal(shownLogin(tab, null), login);
  assert.equal(shownLogin(tab, "l-0"), login);
  assert.equal(shownLogin(tab, "l-1"), null);
  assert.equal(takesInput(situation, entry, login), false);
  assert.equal(takesInput(situation, entry, null), true);
});

test("knows which tab an answer is about", () => {
  const sent = { method: "login.answer", session: "s1", tab: "t1" };
  const state = { ...STATE, pending: [sent] };
  assert.equal(isAnswering(state, "login.answer", TAB), true);
  assert.equal(isAnswering(state, "dialog.answer", TAB), false);
  assert.equal(isAnswering(state, "login.answer", { tab: "t2" }), false);
  const wrong = { ...STATE, failure: { ...sent, code: "wrong-login" } };
  assert.equal(wasLoginWrong(wrong, TAB), true);
  assert.equal(wasLoginWrong(wrong, { tab: "t2" }), false);
  const other = { ...STATE, failure: { ...sent, code: "no-login" } };
  assert.equal(wasLoginWrong(other, TAB), false);
  assert.equal(wasLoginWrong(STATE, TAB), false);
});

test("passes on input only where it belongs", () => {
  const takes = (session, state) => {
    const [entry] = listEntries([{ ...SESSION, ...session }]);
    const situation = describeSituation({ ...STATE, ...state }, entry);
    const takesIt = takesInput(situation, entry);
    // What the page asks can be answered in the same situations.
    assert.ok(mayAct(situation) || !takesIt);
    return takesIt;
  };
  const control = MINE;
  assert.equal(takes({}), false);
  assert.equal(takes({ control: WAITING }), false);
  assert.equal(takes({ control }), true);
  assert.equal(takes({ control: OTHER }), false);
  assert.equal(takes({ control, tabs: [] }), false);
  assert.equal(takes({ control, tabs: [{ ...TAB, crashed: true }] }), false);
  assert.equal(
    takes({ control }, { isKnown: false, connection: "lost" }),
    false,
  );
  // What is typed after giving control is not for the agent.
  const pending = (method) => ({ pending: [{ method, session: "s1" }] });
  assert.equal(takes({ control }, pending("control.give")), false);
  const hidden = { control, blindfold: true };
  assert.equal(takes(hidden, pending("blindfold.off")), false);
  assert.equal(takes({ control }, pending("blindfold.off")), true);
  assert.equal(takes({ control }, pending("blindfold.on")), true);
  assert.equal(takesInput(describeSituation(STATE, null), null), false);
});
