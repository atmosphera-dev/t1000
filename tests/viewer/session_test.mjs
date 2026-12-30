// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";

import { Sessions, applyEvent, readSessions } from "../../viewer/session.js";
import { FakeConnection } from "./fake_connection.mjs";

const ME = "viewer #1";
const TAB = {
  tab: "t",
  title: "",
  url: "",
  asked: false,
  document: null,
  cursor: "default",
  crashed: false,
  loadError: null,
  acceptedBy: null,
  dialog: null,
  login: null,
};
const SESSION = {
  session: "s",
  name: "shop",
  blindfold: false,
  help: null,
  hasWithdrawn: false,
  tabs: [],
};
const HELP = {
  request: 4,
  reason: "Log in.",
  askedBy: "agent #1",
  helper: null,
  isMine: false,
};

// As T1000 tells of it.
const TAKEN = {
  state: "taken",
  request: 4,
  reason: "Log in.",
  asked_by: "agent #1",
  helper: ME,
};

// |events| are [name, data] without the session.
function after(events, sessions = [SESSION]) {
  return events.reduce(
    (all, [name, data]) => applyEvent(all, name, { session: "s", ...data }, ME),
    sessions,
  );
}

function listed(more = {}) {
  return {
    sessions: [
      {
        session: "s",
        name: "shop",
        state: "open",
        blindfold: false,
        tabs: [],
        ...more,
      },
    ],
  };
}

function follow() {
  const connection = new FakeConnection();
  const states = [];
  const sessions = new Sessions({
    connection,
    onChange: (state) => states.push(state),
  });
  sessions.start();
  return { connection, sessions, states };
}

async function followed(more) {
  const all = follow();
  await all.connection.answer("events.subscribe");
  await all.connection.answer("session.list", listed(more));
  all.connection.takeSent();
  all.states.length = 0;
  return all;
}

test("reads the list", () => {
  const help = {
    state: "taken",
    request: 4,
    reason: "Log in.",
    asked_by: "agent #1",
  };
  const read = (helper) =>
    readSessions(
      listed({
        blindfold: true,
        help: { ...help, ...helper },
        tabs: [
          {
            tab: "t",
            title: "Shop",
            url: "http://a/",
            asked: true,
            document: 7,
          },
        ],
      }),
      ME,
    );
  assert.deepEqual(read({}), [
    {
      ...SESSION,
      blindfold: true,
      help: HELP,
      tabs: [
        { ...TAB, title: "Shop", url: "http://a/", asked: true, document: 7 },
      ],
    },
  ]);
  assert.deepEqual(read({ helper: ME })[0].help, {
    ...HELP,
    helper: ME,
    isMine: true,
  });
  assert.equal(read({ helper: "other #2" })[0].help.isMine, false);
  assert.deepEqual(readSessions(listed(), ME), [SESSION]);
});

test("reads what happened to a tab before", () => {
  const read = (more) =>
    readSessions(
      listed({ tabs: [{ tab: "t", state: "open", ...more }] }),
      ME,
    )[0].tabs[0];
  assert.deepEqual(read({}), TAB);
  assert.deepEqual(read({ cursor: "text", crashed: true, load_error: -102 }), {
    ...TAB,
    cursor: "text",
    crashed: true,
    loadError: -102,
  });
  assert.equal(read({ cursor: "custom" }).cursor, "default");
});

test("follows sessions", () => {
  const opened = ["session.opened", { session: "u", name: "" }];
  assert.deepEqual(after([opened, opened]), [
    SESSION,
    { ...SESSION, session: "u", name: "" },
  ]);
  assert.deepEqual(after([["session.ended", {}]]), []);
});

test("follows tabs", () => {
  const events = [
    ["tab.opened", { tab: "t" }],
    ["tab.opened", { tab: "t" }],
    ["tab.opened", { tab: "u" }],
    ["tab.address", { tab: "t", url: "http://a/", asked: true }],
    ["page.failed", { tab: "t", error: -105 }],
    ["tab.title", { tab: "t", title: "A" }],
    ["tab.cursor", { tab: "t", cursor: "pointer" }],
    ["tab.crashed", { tab: "t" }],
    ["tab.ended", { tab: "u" }],
  ];
  const [{ tabs }] = after(events);
  const tab = {
    ...TAB,
    url: "http://a/",
    asked: true,
    title: "A",
    cursor: "pointer",
    crashed: true,
    loadError: -105,
  };
  assert.deepEqual(tabs, [tab]);
  const [loaded] = after([
    ...events,
    ["page.loaded", { tab: "t" }],
    ["tab.cursor", { tab: "t", cursor: "custom" }],
  ]);
  assert.deepEqual(loaded.tabs, [
    { ...tab, crashed: false, loadError: null, cursor: "default" },
  ]);
});

test("knows what a page asks until somebody has answered", () => {
  const asks = { dialog: "d-1", kind: "confirm", text: "Sure?", origin: "o" };
  const known = { ...asks, suggestion: "" };
  const listing = listed({ tabs: [{ tab: "t", dialog: asks }] });
  assert.deepEqual(readSessions(listing, ME)[0].tabs[0].dialog, known);
  const say = (name, more) => [
    `dialog.${name}`,
    { tab: "t", ...asks, ...more },
  ];
  const tab = (...events) =>
    after([["tab.opened", { tab: "t" }], ...events])[0].tabs[0];
  assert.deepEqual(tab(say("opened")).dialog, known);
  assert.equal(tab(say("opened"), say("answered")).dialog, null);
  assert.equal(tab(say("opened"), say("ended")).dialog, null);
  const late = [say("opened", { dialog: "d-2" }), say("answered")];
  assert.equal(tab(say("opened"), ...late).dialog.dialog, "d-2");
});

test("answers the dialog that the person saw", async () => {
  const { connection, sessions } = await followed();
  const dialog = { dialog: "d-1" };
  const answering = sessions.answerDialog("s", "t", dialog, true, "Bob");
  assert.deepEqual(connection.sent.at(-1), [
    "dialog.answer",
    { tab: "t", dialog: "d-1", accept: true, text: "Bob" },
  ]);
  await connection.answer("dialog.answer");
  assert.equal(await answering, true);
  sessions.answerDialog("s", "t", dialog, false, null);
  assert.deepEqual(connection.sent.at(-1)[1], {
    tab: "t",
    dialog: "d-1",
    accept: false,
  });
});

test("gets rid of a dialog whose end it has missed", async () => {
  const dialog = { dialog: "d-1", kind: "alert", text: "", origin: "o" };
  for (const code of ["no-dialog", "other-dialog"]) {
    const tabs = [{ tab: "t", dialog }];
    const { connection, sessions } = await followed({ tabs });
    const [{ session }] = sessions.state.sessions;
    const shown = () => sessions.state.sessions[0].tabs[0].dialog;
    assert.equal(shown().dialog, "d-1");
    const answering = sessions.answerDialog(session, "t", dialog, true, null);
    await connection.refuse("dialog.answer", code);
    assert.equal(await answering, false);
    assert.equal(sessions.state.failure.session, session);
    await connection.answer("session.list", listed({ tabs: [{ tab: "t" }] }));
    assert.equal(shown(), null);
  }
});

test("knows what a server wants until that is over", () => {
  const wants = { login: "l-1", origin: "http://a", realm: "Shop" };
  const known = { ...wants, unencrypted: false };
  const listing = listed({ tabs: [{ tab: "t", login: wants }] });
  assert.deepEqual(readSessions(listing, ME)[0].tabs[0].login, known);
  const say = (name, more) => [
    `login.${name}`,
    { tab: "t", ...wants, ...more },
  ];
  const tab = (...events) =>
    after([["tab.opened", { tab: "t" }], ...events])[0].tabs[0];
  assert.deepEqual(tab(say("needed")).login, known);
  const plain = tab(say("needed", { unencrypted: true })).login;
  assert.equal(plain.unencrypted, true);
  assert.equal(tab(say("needed"), say("ended")).login, null);
  const late = [say("needed", { login: "l-2" }), say("ended")];
  assert.equal(tab(say("needed"), ...late).login.login, "l-2");
});

test("sends a password once and does not keep it", async () => {
  const { connection, sessions } = await followed();
  const login = { login: "l-1" };
  const answering = sessions.answerLogin("s", "t", login, "ann", "hunter2");
  assert.deepEqual(connection.sent.at(-1), [
    "login.answer",
    { tab: "t", login: "l-1", user: "ann", password: "hunter2" },
  ]);
  const [action] = sessions.state.pending;
  assert.deepEqual(action, { method: "login.answer", session: "s", tab: "t" });
  assert.doesNotMatch(JSON.stringify(sessions.state), /hunter2|ann/);
  await connection.refuse("login.answer", "wrong-login");
  assert.equal(await answering, false);
  assert.equal(sessions.state.failure.tab, "t");
  assert.doesNotMatch(JSON.stringify(sessions.state), /hunter2|ann/);
});

test("knows who has accepted the certificate of a page", () => {
  const by = { rule: "*.home" };
  const url = "https://nas.home/";
  const listing = listed({
    tabs: [{ tab: "t", url, certificate: "accepted", certificate_by: by }],
  });
  assert.deepEqual(readSessions(listing, ME)[0].tabs[0].acceptedBy, by);
  const go = (more) => ["tab.address", { tab: "t", asked: false, ...more }];
  const opened = ["tab.opened", { tab: "t" }];
  const there = go({ url, certificate: "accepted", certificate_by: by });
  const tab = (...events) => after([opened, ...events])[0].tabs[0];
  assert.deepEqual(tab(there).acceptedBy, by);
  const unsure = go({ url, certificate: "accepted" });
  assert.deepEqual(tab(unsure).acceptedBy, {});
  assert.equal(tab(there, go({ url: "https://a/" })).acceptedBy, null);
});

test("knows whether a tab is where somebody asked for", () => {
  const go = (url, asked) => ["tab.address", { tab: "t", url, asked }];
  const failed = ["page.failed", { tab: "t", error: -105 }];
  const crashed = ["tab.crashed", { tab: "t" }];
  const tab = (...events) =>
    after([["tab.opened", { tab: "t" }], ...events])[0].tabs[0];
  assert.deepEqual(tab(go("http://a/", true)), {
    ...TAB,
    url: "http://a/",
    asked: true,
  });
  assert.deepEqual(tab(go("http://a/", true), go("http://b/", false)), {
    ...TAB,
    url: "http://b/",
  });
  // After a crash the tab is still where it was before. Only another load mends
  // what went wrong.
  const off = go("http://off/", true);
  const before = go("http://a/", false);
  assert.equal(tab(off, failed, before).loadError, -105);
  assert.equal(tab(off, crashed, before).crashed, true);
  assert.equal(tab(off, failed, off).loadError, null);
  assert.equal(tab(off, crashed, off).crashed, false);
  // With a page there, it is no news that somebody asks.
  const there = [off[0], { ...off[1], document: 7 }];
  assert.deepEqual(tab(off, failed, there), {
    ...TAB,
    url: "http://off/",
    asked: true,
    document: 7,
    loadError: -105,
  });
  assert.equal(tab(there, before).document, null);
});

test("follows a request for help", () => {
  const asked = [
    "help.asked",
    { request: 4, reason: "Log in.", by: "agent #1" },
  ];
  const help = (...events) => after([asked, ...events])[0].help;
  assert.deepEqual(help(), HELP);
  const mine = { ...HELP, helper: ME, isMine: true };
  assert.deepEqual(help(["help.taken", { by: ME }]), mine);
  const other = { ...HELP, helper: "other #2" };
  assert.deepEqual(help(["help.taken", { by: "other #2" }]), other);
  assert.deepEqual(
    help(["help.taken", { by: ME }], ["help.left", { by: ME }]),
    HELP,
  );
  assert.equal(help(["help.given-back", { by: ME }]), null);
  assert.equal(help(["help.withdrawn", { by: "agent #1" }]), null);
});

test("remembers a withdrawn request until the agent goes on", () => {
  const asked = [
    "help.asked",
    { request: 4, reason: "Log in.", by: "agent #1" },
  ];
  const has = (...events) => after([asked, ...events])[0].hasWithdrawn;
  const withdrawn = ["help.withdrawn", { by: "agent #1" }];
  assert.equal(has(), false);
  assert.equal(has(withdrawn), true);
  assert.equal(has(withdrawn, asked), false);
  const address = (asked) => ["tab.address", { tab: "t", url: "", asked }];
  assert.equal(has(withdrawn, address(true)), false);
  assert.equal(has(withdrawn, address(false)), true, "that was a link");
  const there = [
    "tab.address",
    { tab: "t", url: "", asked: true, document: 7 },
  ];
  assert.equal(has(withdrawn, there), true, "asked for before that");
  assert.equal(has(["help.given-back", { by: ME }]), false);
});

test("follows the blindfold", () => {
  const on = after([["blindfold.on", { by: ME }]]);
  assert.equal(on[0].blindfold, true);
  assert.equal(after([["blindfold.off", { by: ME }]], on)[0].blindfold, false);
});

test("changes nothing for what it does not know", () => {
  const sessions = after([["tab.opened", { tab: "t" }]]);
  for (const [name, data] of [
    ["tab.new-thing", { tab: "t" }],
    ["tab.title", { tab: "u", title: "A" }],
    ["tab.title", { session: "u", tab: "t", title: "A" }],
    ["session.ended", { session: "u" }],
  ]) {
    assert.deepEqual(after([[name, data]], sessions), sessions, name);
  }
});

test("changes nothing in place", () => {
  const freeze = (value) => {
    if (typeof value === "object" && value !== null) {
      Object.values(value).forEach(freeze);
      Object.freeze(value);
    }
    return value;
  };
  const sessions = freeze(after([["tab.opened", { tab: "t" }]]));
  after(
    [
      ["tab.title", { tab: "t", title: "A" }],
      ["tab.ended", { tab: "t" }],
    ],
    sessions,
  );
});

test("asks for everything, and applies what came meanwhile again", async () => {
  const { connection, sessions } = follow();
  assert.deepEqual(connection.takeSent(), [
    [
      "events.subscribe",
      {
        prefixes: [
          "session.",
          "tab.",
          "page.",
          "dialog.",
          "login.",
          "help.",
          "blindfold.",
        ],
      },
    ],
    ["session.list", undefined],
  ]);
  connection.tell("event", "session.opened", { session: "u", name: "new" });
  connection.tell("event", "tab.opened", { session: "s", tab: "t" });
  assert.equal(sessions.state.isKnown, false);
  await connection.answer("session.list", listed({ tabs: [{ tab: "t" }] }));
  assert.equal(sessions.state.isKnown, true);
  assert.deepEqual(sessions.state.sessions, [
    { ...SESSION, tabs: [TAB] },
    { ...SESSION, session: "u", name: "new" },
  ]);
});

test("gives a new state for each event", async () => {
  const { connection, states } = await followed();
  connection.tell("event", "blindfold.on", { session: "s", by: ME });
  connection.tell("event", "session.ended", { session: "s" });
  assert.deepEqual(
    states.map(({ sessions }) => sessions.map(({ blindfold }) => blindfold)),
    [[true], []],
  );
});

test("asks again after events were dropped", async () => {
  const { connection, sessions } = await followed();
  connection.tell("event", "events.dropped", { count: 3 });
  assert.deepEqual(connection.takeSent(), [["session.list", undefined]]);
  assert.equal(sessions.state.isBehind, true);
  // What it knows still counts until then.
  connection.tell("event", "blindfold.on", { session: "s", by: ME });
  assert.equal(sessions.state.sessions[0].blindfold, true);
  await connection.answer("session.list", listed({ name: "late" }));
  const [session] = sessions.state.sessions;
  assert.deepEqual([session.name, session.blindfold], ["late", true]);
  assert.equal(sessions.state.isBehind, false);
  // Nor is it behind on another connection, which asks for all of it.
  connection.tell("event", "events.dropped", { count: 3 });
  await connection.change("lost");
  assert.equal(sessions.state.isBehind, false);
});

test("keeps what it knew while the connection is lost", async () => {
  const { connection, sessions } = await followed();
  await connection.change("lost");
  assert.equal(sessions.state.connection, "lost");
  assert.equal(sessions.state.isKnown, false);
  assert.deepEqual(sessions.state.sessions, [SESSION]);
  await connection.change("open");
  await connection.answer("events.subscribe");
  await connection.answer("session.list", { sessions: [] });
  assert.equal(sessions.state.isKnown, true);
  assert.deepEqual(sessions.state.sessions, []);
});

test("says why T1000 refuses", async () => {
  const { connection, sessions } = follow();
  connection.problem = { code: "wrong-token" };
  await connection.change("refused");
  assert.equal(sessions.state.problem.code, "wrong-token");
});

test("passes on what a person does about help", async () => {
  const actions = {
    take: "help.take",
    giveBack: "help.give-back",
    turnBlindfoldOn: "blindfold.on",
    turnBlindfoldOff: "blindfold.off",
  };
  for (const [name, method] of Object.entries(actions)) {
    const { connection, sessions, states } = await followed({ help: TAKEN });
    const done = sessions[name]("s");
    const more = name === "giveBack" ? { request: 4 } : {};
    assert.deepEqual(connection.takeSent(), [
      [method, { session: "s", ...more }],
    ]);
    assert.deepEqual(states.at(-1).pending, [{ method, session: "s" }]);
    await connection.answer(method);
    assert.equal(await done, true);
    assert.deepEqual(states.at(-1).pending, []);
    assert.equal(states.at(-1).failure, null);
  }
});

test("waits for all input before it lets agents see", async () => {
  for (const [name, method] of [
    ["giveBack", "help.give-back"],
    ["turnBlindfoldOff", "blindfold.off"],
  ]) {
    const { connection, sessions } = await followed({ help: TAKEN });
    const more = name === "giveBack" ? { request: 4 } : {};
    let isFine = true;
    const done = sessions[name]("s", () => isFine);
    assert.deepEqual(connection.takeSent(), [
      ["help.status", { session: "s" }],
    ]);
    assert.deepEqual(sessions.state.pending, [{ method, session: "s" }]);
    await connection.answer("help.status");
    assert.deepEqual(connection.takeSent(), [
      [method, { session: "s", ...more }],
    ]);
    await connection.answer(method);
    assert.equal(await done, true);

    // Something has failed until then.
    const stopped = sessions[name]("s", () => isFine);
    isFine = false;
    await connection.answer("help.status");
    assert.equal(await stopped, false);
    assert.deepEqual(connection.takeSent(), [
      ["help.status", { session: "s" }],
    ]);
    assert.deepEqual(sessions.state.pending, []);
    assert.equal(sessions.state.failure, null);
  }
});

test("gives back the request that was open when the person said so", async () => {
  const { connection, sessions } = await followed({ help: TAKEN });
  sessions.giveBack("s", () => true);
  const by = "agent #1";
  connection.tell("event", "help.withdrawn", { session: "s", by });
  const asked = { session: "s", by, reason: "Again.", request: 5 };
  connection.tell("event", "help.asked", asked);
  connection.takeSent();
  await connection.answer("help.status");
  assert.deepEqual(connection.takeSent(), [
    ["help.give-back", { session: "s", request: 4 }],
  ]);
});

test("says why an action failed, until the next one", async () => {
  const { connection, sessions } = await followed();
  const done = sessions.take("s");
  await connection.refuse("help.take", "taken-by-other");
  assert.equal(await done, false);
  assert.deepEqual(sessions.state.failure, {
    method: "help.take",
    session: "s",
    code: "taken-by-other",
    message: "It is taken-by-other.",
  });
  sessions.take("s");
  assert.equal(sessions.state.failure, null);
});

test("says nothing when a use of the page comes too late to help", async () => {
  const { connection, sessions } = await followed({ help: TAKEN });
  for (const code of ["taken-by-other", "no-help-request"]) {
    const done = sessions.takeByUse("s");
    assert.deepEqual(connection.takeSent(), [["help.take", { session: "s" }]]);
    assert.deepEqual(sessions.state.pending, [
      { method: "help.take", session: "s" },
    ]);
    await connection.refuse("help.take", code);
    assert.equal(await done, false);
    assert.equal(sessions.state.failure, null);
    assert.deepEqual(sessions.state.pending, []);
  }
  const done = sessions.takeByUse("s");
  await connection.refuse("help.take", "no-answer");
  assert.equal(await done, false);
  assert.equal(sessions.state.failure.code, "no-answer");
});

test("hears nothing after it has stopped", async () => {
  const { connection, sessions, states } = await followed();
  connection.tell("event", "events.dropped", { count: 1 });
  states.length = 0;
  sessions.stop();
  await connection.answer("session.list", { sessions: [] });
  await connection.change("lost");
  assert.deepEqual(states, []);
  assert.equal(connection.listeners, 0);
});
