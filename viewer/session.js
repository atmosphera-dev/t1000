// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What there is to watch, and who works on it: the state that a view shows, and
// what a person can do about it.

const EVENTS = [
  "session.",
  "tab.",
  "page.",
  "dialog.",
  "login.",
  "help.",
  "control.",
  "blindfold.",
];

// The answer was for something that is not there any more.
const IS_BEHIND = ["no-dialog", "other-dialog", "no-login", "login-changed"];

function newTab(tab) {
  return {
    tab,
    title: "",
    url: "",
    // The tab is not at |url|: somebody asked for it, and it loads or has failed.
    asked: false,
    document: null, // The number of the page at |url|, or null if nobody knows.
    cursor: "default", // A CSS name for the mouse pointer.
    crashed: false,
    loadError: null, // Chromium's number.
    // Why the certificate of the page at |url| counts although it is not trusted, as
    // {rule} or {by, by_kind}, or {} if that is not certain. null if it is trusted.
    acceptedBy: null,
    // What the page asks: |dialog| (its handle), |kind|, |text|, |origin| and
    // |suggestion|. The page stands still until somebody answers.
    dialog: null,
    // What the server of the page wants before it shows that: |login| (its handle),
    // |origin|, |realm|, and whether the way there is |unencrypted|.
    login: null,
  };
}

// |hasWithdrawn|: the agent has taken its last request back, and has not opened
// another address since.
function newSession(session, name) {
  return {
    session,
    name,
    blindfold: false,
    control: null,
    hasWithdrawn: false,
    tabs: [],
  };
}

// The turn of a person. |holder| has control, or is null while an agent waits for
// somebody who takes it. |reason| says what for, or is "" if nobody has asked.
// |isMine|: this connection has control.
function newControl(reason, holder, caller) {
  return { reason, holder, isMine: holder !== null && holder === caller };
}

// The answer to "session.list" as sessions of the state. |caller| is the name of
// this connection.
export function readSessions({ sessions }, caller) {
  return sessions.map((known) => ({
    ...newSession(known.session, known.name),
    blindfold: known.blindfold,
    control: known.control
      ? newControl(
          known.control.reason ?? "",
          known.control.holder ?? null,
          caller,
        )
      : null,
    tabs: known.tabs.map((tab) => ({
      ...newTab(tab.tab),
      title: tab.title ?? "",
      url: tab.url ?? "",
      asked: tab.asked ?? false,
      document: tab.document ?? null,
      cursor: readCursor(tab.cursor ?? "default"),
      crashed: tab.crashed ?? false,
      loadError: tab.load_error ?? null,
      acceptedBy: readAcceptance(tab),
      dialog: tab.dialog ? readDialog(tab.dialog) : null,
      login: tab.login ? readLogin(tab.login) : null,
    })),
  }));
}

function readDialog({ dialog, kind, text, origin, suggestion = "" }) {
  return { dialog, kind, text, origin, suggestion };
}

function readLogin({ login, origin, realm, unencrypted = false }) {
  return { login, origin, realm, unencrypted };
}

// It may be about a dialog before the one that is open now.
function withoutDialog({ dialog }, tab) {
  return tab.dialog?.dialog === dialog ? { dialog: null } : {};
}

// The same.
function withoutLogin({ login }, tab) {
  return tab.login?.login === login ? { login: null } : {};
}

function readAcceptance({ certificate, certificate_by: by }) {
  return certificate === "accepted" ? (by ?? {}) : null;
}

// The page's own image does not come along.
function readCursor(cursor) {
  return cursor === "custom" ? "default" : cursor;
}

// Whether a "tab.address" comes because somebody asks for the address. It comes
// again with the |document| when the page is there.
function hasJustAsked({ asked, document }) {
  return asked && document === undefined;
}

const TAB_CHANGES = {
  // After a crash or a failed load it tells where the tab still is.
  "tab.address": (data) => ({
    url: data.url,
    asked: data.asked,
    document: data.document ?? null,
    acceptedBy: readAcceptance(data),
    ...(hasJustAsked(data) && { crashed: false, loadError: null }),
  }),
  "tab.title": ({ title }) => ({ title }),
  "tab.cursor": ({ cursor }) => ({ cursor: readCursor(cursor) }),
  "tab.crashed": () => ({ crashed: true }),
  "page.loaded": () => ({ crashed: false, loadError: null }),
  "page.failed": ({ error }) => ({ loadError: error }),
  "dialog.opened": (data) => ({ dialog: readDialog(data) }),
  "dialog.answered": withoutDialog,
  "dialog.ended": withoutDialog,
  "login.needed": (data) => ({ login: readLogin(data) }),
  "login.ended": withoutLogin,
};

const SESSION_CHANGES = {
  // It can also be for the person who has control already.
  "help.asked": ({ control }, { reason }, caller) => ({
    control: newControl(reason, control?.holder ?? null, caller),
    hasWithdrawn: false,
  }),
  "help.withdrawn": () => ({ control: null, hasWithdrawn: true }),
  "control.taken": ({ control }, { by }, caller) => ({
    control: newControl(control?.reason ?? "", by, caller),
    hasWithdrawn: false,
  }),
  "control.given": () => ({ control: null }),
  // A request waits for somebody else then.
  "control.left": ({ control }, { request }) => ({
    control: request ? newControl(control?.reason ?? "", null, null) : null,
  }),
  // Links and the page itself also lead to other addresses.
  "tab.address": (_, data) =>
    hasJustAsked(data) ? { hasWithdrawn: false } : {},
  "blindfold.on": () => ({ blindfold: true }),
  "blindfold.off": () => ({ blindfold: false }),
};

function changeTabs(tabs, name, data) {
  if (name === "tab.opened") {
    const isKnown = tabs.some(({ tab }) => tab === data.tab);
    return isKnown ? tabs : [...tabs, newTab(data.tab)];
  }
  if (name === "tab.ended") {
    return tabs.filter(({ tab }) => tab !== data.tab);
  }
  const change = TAB_CHANGES[name];
  return change
    ? tabs.map((tab) =>
        tab.tab === data.tab ? { ...tab, ...change(data, tab) } : tab,
      )
    : tabs;
}

// |sessions| after an event. Nothing is changed in place. An event that they
// already tell of does no harm.
export function applyEvent(sessions, name, data, caller) {
  if (name === "session.opened") {
    const isKnown = sessions.some(({ session }) => session === data.session);
    return isKnown
      ? sessions
      : [...sessions, newSession(data.session, data.name)];
  }
  if (name === "session.ended") {
    return sessions.filter(({ session }) => session !== data.session);
  }
  const change = SESSION_CHANGES[name] ?? (() => ({}));
  return sessions.map((session) =>
    session.session === data.session
      ? {
          ...session,
          ...change(session, data, caller),
          tabs: changeTabs(session.tabs, name, data),
        }
      : session,
  );
}

// Follows the sessions of T1000 over |connection| from start() to stop(). Whenever
// something is different, |onChange| gets a new state:
//   connection  as in Connection
//   problem     why T1000 refuses the connection, or null
//   isKnown     false until T1000 has told what there is, also after the
//               connection was lost: the sessions are then those from before
//   isBehind    events were lost, and T1000 has not told yet what there is now
//   sessions    a list of |session|, |name|, |blindfold|, |control| and |tabs|,
//               see newSession(), newControl() and newTab()
//   pending     the actions that T1000 has not answered yet, as {method, session},
//               and |tab| if it is about one
//   failure     why the last action failed: the same, with |code| and |message|, or
//               null
//
// The actions promise whether they worked. What they change comes as a new state.
export class Sessions {
  #connection;
  #onChange;
  #state;
  #stopListening = null;
  // What came before the answer to "session.list", which may tell of it already;
  // null if there is no such call.
  #early = null;

  constructor({ connection, onChange }) {
    this.#connection = connection;
    this.#onChange = onChange;
    this.#state = {
      connection: connection.state,
      problem: connection.problem,
      isKnown: false,
      isBehind: false,
      sessions: [],
      pending: [],
      failure: null,
    };
  }

  get state() {
    return this.#state;
  }

  start() {
    if (this.#stopListening) {
      return;
    }
    this.#stopListening = this.#connection.listen({
      changed: () => this.#onConnection(),
      event: (name, data) => this.#onEvent(name, data),
    });
    this.#onConnection();
  }

  stop() {
    this.#stopListening?.();
    this.#stopListening = null;
    this.#early = null;
  }

  // The agent waits from then on.
  takeControl(session) {
    return this.#act("control.take", session);
  }

  // Also ends the blindfold. T1000 first carries out all input that was sent before.
  // What of it has failed is known by then, and |mayGoOn()| says whether to give
  // control all the same.
  giveControl(session, mayGoOn) {
    return this.#act("control.give", session, mayGoOn);
  }

  turnBlindfoldOn(session) {
    return this.#act("blindfold.on", session);
  }

  // As giveControl(): agents see the page again.
  turnBlindfoldOff(session, mayGoOn) {
    return this.#act("blindfold.off", session, mayGoOn);
  }

  // |text| is for a prompt, or null.
  answerDialog(session, tab, { dialog }, accept, text) {
    const parameters = { tab, dialog, accept, ...(text !== null && { text }) };
    return this.#send("dialog.answer", session, parameters);
  }

  // |tab| waits for it. Nothing of this gets into the state.
  answerLogin(session, tab, { login }, user, password) {
    const parameters = { tab, login, user, password };
    return this.#send("login.answer", session, parameters);
  }

  #change(difference) {
    this.#state = { ...this.#state, ...difference };
    this.#onChange(this.#state);
  }

  #onConnection() {
    const { state, problem } = this.#connection;
    this.#early = null;
    this.#change({
      connection: state,
      problem,
      isKnown: false,
      isBehind: false,
    });
    if (state === "open" && this.#stopListening) {
      this.#ignoreLoss(
        this.#connection.call("events.subscribe", { prefixes: EVENTS }),
      );
      this.#list();
    }
  }

  // Asks for everything. What happens before the answer is applied to it again.
  async #list() {
    const early = [];
    this.#early = early;
    const answer = await this.#ignoreLoss(
      this.#connection.call("session.list"),
    );
    if (answer === null || early !== this.#early) {
      return; // Another connection, or a later question.
    }
    this.#early = null;
    const { caller } = this.#connection;
    let sessions = readSessions(answer, caller);
    for (const [name, data] of early) {
      sessions = applyEvent(sessions, name, data, caller);
    }
    this.#change({ sessions, isKnown: true, isBehind: false });
  }

  // The answer, or null if there is none because the connection has ended. Then
  // everything starts again with the next one.
  async #ignoreLoss(call) {
    try {
      return await call;
    } catch (error) {
      if (["connection-lost", "shutting-down"].includes(error.code)) {
        return null;
      }
      throw error;
    }
  }

  #onEvent(name, data) {
    if (name === "events.dropped") {
      this.#list();
      this.#change({ isBehind: true });
      return;
    }
    this.#early?.push([name, data]);
    if (this.#state.isKnown) {
      const { sessions } = this.#state;
      const { caller } = this.#connection;
      this.#change({ sessions: applyEvent(sessions, name, data, caller) });
    }
  }

  #act(method, session, mayGoOn = null) {
    return this.#send(method, session, { session }, mayGoOn);
  }

  // |session| is the one that it is about.
  async #send(method, session, parameters, mayGoOn = null) {
    const { tab } = parameters;
    const action = { method, session, ...(tab && { tab }) };
    this.#change({ pending: [...this.#state.pending, action], failure: null });
    let failure = null;
    let isDone = false;
    try {
      if (mayGoOn) {
        // Any command on the session waits for the input before it, and whatever
        // T1000 tells comes in its order.
        await this.#connection.call("help.status", { session });
      }
      if (!mayGoOn || mayGoOn()) {
        await this.#connection.call(method, parameters);
        isDone = true;
      }
    } catch ({ code, message }) {
      failure = { ...action, code, message };
    }
    if (IS_BEHIND.includes(failure?.code)) {
      this.#list(); // The end of the one that is shown got lost.
    }
    this.#change({
      pending: this.#state.pending.filter((other) => other !== action),
      failure: failure ?? this.#state.failure,
    });
    return isDone;
  }
}
