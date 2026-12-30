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
  requestElsewhere,
  shownLogin,
  stillCancelled,
  takesInput,
  takesRequestByUse,
  titleOf,
  visibleSessions,
  wasLoginWrong,
} from "../../viewer/situation.js";

const TAB = { tab: "t1", title: "Sign in", crashed: false };
const SESSION = {
  session: "s1",
  name: "Order boots",
  blindfold: false,
  help: null,
  hasWithdrawn: false,
  tabs: [TAB],
};
const WAITING = { reason: "Log in.", helper: null, isMine: false };
const MINE = { ...WAITING, helper: "viewer #1", isMine: true };
const OTHER = { ...WAITING, helper: "viewer #2" };
const EMPTY = { session: "s2", name: "", help: null, tabs: [] };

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
      { ...SESSION, tabs: [{ ...TAB, dialog }] },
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
  const [asking] = listEntries([{ ...SESSION, help: WAITING }]);
  assert.equal(
    labelOf(asking, entries[2]),
    "Order boots / Sign in (asks for help)",
  );
  assert.equal(labelOf(asking, asking), "Order boots / Sign in");
});

test("goes on showing what is shown", () => {
  const make = (session, help, ...tabs) => ({
    session,
    help,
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
  assert.equal(titleOf([{ ...SESSION, help: MINE }]), "T1000");
  const asking = { ...SESSION, help: WAITING };
  assert.equal(titleOf([EMPTY, asking]), "Help: Order boots - T1000");
});

test("tells of requests in other sessions", () => {
  const sessions = [
    { ...SESSION, help: WAITING },
    { ...EMPTY, help: WAITING },
    { ...EMPTY, session: "s3", name: "Third", help: MINE },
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

test("describes who works on the page", () => {
  const watching = describe({});
  assert.deepEqual(watching, {
    kind: "watching",
    title: "The agent is working",
    text: "You can watch, and click or type in the page at any time.",
    reason: "",
    showsCommand: false,
    action: null,
    blindfold: null,
    isActing: false,
    isTurning: false,
  });
  const asked = describe({ help: WAITING });
  assert.deepEqual(
    [asked.kind, asked.reason, asked.action, asked.blindfold],
    ["asked", "Log in.", "help", null],
  );
  const helping = describe({ help: MINE });
  assert.deepEqual(
    [helping.kind, helping.reason, helping.action, helping.blindfold],
    ["helping", "Log in.", "give-back", false],
  );
  assert.equal(helping.text, "The agent waits and can see the page.");
  const other = describe({ help: OTHER });
  assert.deepEqual([other.kind, other.action], ["other", null]);
  assert.equal(
    describe({ hasWithdrawn: true }).title,
    "The agent no longer needs help",
  );
});

test("says who helps whom", () => {
  assert.equal(describe({ help: WAITING }).title, "The agent needs your help");
});

test("lets the use of the page take a request that waits", () => {
  const takes = (session, pending = []) =>
    takesRequestByUse(describe(session, { pending }));
  assert.equal(takes({ help: WAITING }), true);
  assert.equal(takes({}), false);
  assert.equal(takes({ help: MINE }), false);
  assert.equal(takes({ help: OTHER }), false);
  // It is on its way already.
  const pending = (method) => [{ method, session: "s1" }];
  assert.equal(takes({ help: WAITING }, pending("help.take")), false);
  // Who still gives back one request does not take the next.
  assert.equal(takes({ help: WAITING }, pending("help.give-back")), false);
});

test("offers no clicks on a page that has crashed", () => {
  const tabs = [{ ...TAB, crashed: true }];
  assert.match(describe({ tabs }).text, /^Its page has crashed/);
  assert.equal(describe({ tabs, help: MINE }).action, "give-back");
});

test("says that a page did not load", () => {
  const tabs = [{ ...TAB, loadError: -105 }];
  assert.match(describe({ tabs }).text, /^The last address did not load/);
});

test("says what a blindfold does, and always lets it end", () => {
  const helping = describe({ help: MINE, blindfold: true });
  assert.equal(helping.blindfold, true);
  assert.equal(
    helping.text,
    "The agent waits and sees nothing until you give back.",
  );
  for (const more of [{}, { hasWithdrawn: true }]) {
    const left = describe({ ...more, blindfold: true });
    assert.equal(left.blindfold, true);
    assert.match(left.text, /sees nothing/);
  }
});

test("is busy only with what has not happened yet", () => {
  const busy = (session, method, of = "s1") => {
    const pending = [{ method, session: of }];
    const { isActing, isTurning } = describe(session, { pending });
    return [isActing, isTurning];
  };
  const blindfold = true;
  assert.deepEqual(busy({ help: WAITING }, "help.take"), [true, false]);
  assert.deepEqual(busy({ help: MINE }, "help.give-back"), [true, false]);
  // The agent has withdrawn that one and asks again.
  assert.deepEqual(busy({ help: WAITING }, "help.give-back"), [true, false]);
  assert.deepEqual(busy({ help: OTHER }, "help.give-back"), [false, false]);
  assert.deepEqual(busy({ help: MINE }, "blindfold.on"), [false, true]);
  assert.deepEqual(busy({ help: MINE, blindfold }, "blindfold.off"), [
    false,
    true,
  ]);
  assert.deepEqual(busy({ help: MINE }, "help.give-back", "s2"), [
    false,
    false,
  ]);
  // The event has come before the answer. The next press counts.
  assert.deepEqual(busy({ help: MINE }, "help.take"), [false, false]);
  assert.deepEqual(busy({ help: MINE, blindfold }, "blindfold.on"), [
    false,
    false,
  ]);
  assert.deepEqual(busy({ help: MINE }, "blindfold.off"), [false, false]);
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

test("asks for a login until the person cancels that", () => {
  const login = { login: "l-1", origin: "http://a", realm: "" };
  const tab = { ...TAB, login };
  const [entry] = listEntries([{ ...SESSION, tabs: [tab] }]);
  const situation = describeSituation(STATE, entry);
  assert.equal(shownLogin(situation, null, null), null);
  assert.equal(shownLogin(situation, { ...TAB, login: null }, null), null);
  assert.equal(shownLogin(situation, tab, null), login);
  assert.equal(shownLogin(situation, tab, "l-0"), login);
  assert.equal(shownLogin(situation, tab, "l-1"), null);
  assert.equal(shownLogin(describe({ help: MINE }), tab, null), login);
  assert.equal(shownLogin(describe({ help: OTHER }), tab, null), null);
  assert.equal(takesInput(situation, entry, login), false);
  assert.equal(takesInput(situation, entry, null), true);
});

test("does not bring back a login that was cancelled meanwhile", () => {
  assert.equal(stillCancelled(null, null), null);
  assert.equal(stillCancelled("l-1", "l-1"), null);
  assert.equal(stillCancelled(null, "l-1"), "l-1");
  assert.equal(stillCancelled("l-1", "l-2"), "l-2");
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
    return takesInput(describeSituation({ ...STATE, ...state }, entry), entry);
  };
  assert.equal(takes({}), true);
  assert.equal(takes({ help: WAITING }), true);
  assert.equal(takes({ help: MINE }), true);
  assert.equal(takes({ help: OTHER }), false);
  assert.equal(takes({ tabs: [] }), false);
  assert.equal(takes({ tabs: [{ ...TAB, crashed: true }] }), false);
  assert.equal(takes({}, { isKnown: false, connection: "lost" }), false);
  // What is typed after giving back is not for the agent.
  const pending = (method) => ({ pending: [{ method, session: "s1" }] });
  assert.equal(takes({ help: MINE }, pending("help.give-back")), false);
  const hidden = { help: MINE, blindfold: true };
  assert.equal(takes(hidden, pending("blindfold.off")), false);
  assert.equal(takes({ help: MINE }, pending("blindfold.off")), true);
  assert.equal(takes({ help: MINE }, pending("blindfold.on")), true);
  assert.equal(takesInput(describeSituation(STATE, null), null), false);
});
