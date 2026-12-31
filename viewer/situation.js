// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What the views show, made from the state of Sessions. No view and no connection
// in here: only state in, and state out.

// What there is to see. After a refusal there is nothing: what the viewer still
// knows is from another time, and it cannot get it back.
export function visibleSessions({ connection, sessions }) {
  return connection === "refused" ? [] : sessions;
}

// What one can choose: every tab, and sessions without one.
export function listEntries(sessions) {
  return sessions.flatMap((session) =>
    (session.tabs.length > 0 ? session.tabs : [null]).map((tab) => ({
      id: tab?.tab ?? session.session,
      session,
      tab,
    })),
  );
}

function isWaiting({ control }) {
  return control !== null && control.holder === null;
}

// The entry to show, or null if there is none: the one with |id| as long as it is
// there, then another tab of |session|, then one where help is wanted.
export function chooseEntry(entries, { id, session } = {}) {
  return (
    entries.find((entry) => entry.id === id) ??
    entries.find((entry) => entry.session.session === session) ??
    entries.find((entry) => isWaiting(entry.session)) ??
    entries[0] ??
    null
  );
}

function nameOf(session) {
  return session.name || "Session without a name";
}

// For the menu. What is |shown| says at length that help is wanted.
export function labelOf({ session, tab }, shown) {
  const page = tab === null ? "no page" : tab.title || "New page";
  const isElsewhere = session.session !== shown?.session.session;
  const mark = isElsewhere && isWaiting(session) ? " (asks for help)" : "";
  return `${nameOf(session)} / ${page}${mark}`;
}

// The title of the viewer. It is all one sees of a tab in the background.
export function titleOf(sessions) {
  const asking = sessions.find(isWaiting);
  return asking ? `Help: ${nameOf(asking)} - T1000` : "T1000";
}

// Says who wants help while the person looks at another session, or "".
export function requestElsewhere(sessions, shown) {
  const names = sessions
    .filter((session) => session.session !== shown && isWaiting(session))
    .map(nameOf);
  return names.length > 0 ? `Help is wanted in: ${names.join(", ")}` : "";
}

const NOTHING = {
  text: "",
  reason: "", // In the words of the agent.
  showsCommand: false, // How to get another link.
  action: null, // "take" or "give"
  blindfold: null, // Whether it is on, or null if it is not for this person.
  // The person has asked for this already, and it has not happened yet. What the
  // state shows has happened, also if the answer of T1000 is still on its way.
  isActing: false, // |action|
  isTurning: false, // The other setting of |blindfold|.
};

const METHODS = { take: "control.take", give: "control.give" };

const HOW_TO_ACT = "To click or type, take control.";
const WATCHING = `You are watching. ${HOW_TO_ACT}`;
const HAS_CRASHED =
  "Its page has crashed. It comes back when somebody opens an address in it.";
const DID_NOT_LOAD = `The last address did not load. ${HOW_TO_ACT}`;
const AFTER_WITHDRAWAL = `It withdrew its request and goes on by itself. ${HOW_TO_ACT}`;
const IS_BLINDFOLDED =
  "It sees nothing while the blindfold is on. To end that, take control and " +
  "give it back.";

function describeConnection({ connection, problem, sessions }) {
  if (connection === "refused") {
    return problem?.code === "wrong-token"
      ? {
          kind: "refused",
          title: "This link does not work",
          text: "The access token in it is missing or wrong.",
          showsCommand: true,
        }
      : {
          kind: "refused",
          title: "T1000 refuses the connection",
          text: problem?.message ?? "",
        };
  }
  if (connection === "lost" || sessions.length > 0) {
    return {
      kind: "lost",
      title: "The connection is lost",
      text: "The viewer goes on trying. T1000 may have stopped.",
    };
  }
  return { kind: "connecting", title: "Connecting" };
}

function describeSession({ control, blindfold, hasWithdrawn }, tab) {
  if (control === null) {
    return {
      kind: "watching",
      title: "The agent has control",
      text: blindfold
        ? IS_BLINDFOLDED
        : tab?.crashed
          ? HAS_CRASHED
          : hasWithdrawn
            ? AFTER_WITHDRAWAL
            : (tab?.loadError ?? null) !== null
              ? DID_NOT_LOAD
              : WATCHING,
      action: "take",
    };
  }
  if (control.isMine) {
    return {
      kind: "control",
      title: "You have control",
      reason: control.reason,
      text: blindfold
        ? "The agent waits and sees nothing until you give control."
        : "The agent waits and can see the page.",
      blindfold,
      action: "give",
    };
  }
  if (control.holder !== null) {
    return {
      kind: "other",
      title: "Somebody else has control",
      text: "You are watching.",
    };
  }
  return {
    kind: "asked",
    title: "The agent needs your help",
    reason: control.reason,
    action: "take",
  };
}

// What is going on, for the entry that is shown. |kind| is "connecting", "lost",
// "refused", "empty", "watching", "asked", "control" or "other".
export function describeSituation(state, entry) {
  if (!state.isKnown) {
    return { ...NOTHING, ...describeConnection(state) };
  }
  if (entry === null) {
    return {
      ...NOTHING,
      kind: "empty",
      title: "No session yet",
      text: "It shows up here as soon as an agent opens one.",
    };
  }
  const { session } = entry.session;
  const isPending = (wanted) =>
    state.pending.some(
      (action) => action.session === session && action.method === wanted,
    );
  const now = { ...NOTHING, ...describeSession(entry.session, entry.tab) };
  return {
    ...now,
    isActing: now.action !== null && isPending(METHODS[now.action]),
    isTurning:
      now.blindfold !== null &&
      isPending(now.blindfold ? "blindfold.off" : "blindfold.on"),
  };
}

// Whether the address of |tab| may be another one than that of the page on the
// screen. |picture| shows it, or is null.
export function isAddressChanging({ isBehind }, tab, picture) {
  return isBehind || (picture !== null && picture.document !== tab.document);
}

// The login that the page needs, or null. |cancelled| is one that the person does not
// want to answer: then they see what the browser shows without it.
export function shownLogin(tab, cancelled) {
  const login = tab?.login ?? null;
  return login?.login === cancelled ? null : login;
}

// Whether the person has sent something for |tab| that is not answered yet.
export function isAnswering({ pending }, method, tab) {
  return pending.some((one) => one.method === method && one.tab === tab?.tab);
}

// Whether the server did not take what the person has sent for |tab|. The box for
// that says so, and nobody else has to.
export function wasLoginWrong({ failure }, tab) {
  return failure?.code === "wrong-login" && failure.tab === tab?.tab;
}

// Whether the person can answer what the page asks, and change what agents see. Not
// while they let the agent see it again: what they type then is not for the agent.
export function mayAct({ kind, blindfold, isActing, isTurning }) {
  return kind === "control" && !isActing && !(blindfold === true && isTurning);
}

// Whether what the person does goes to the page. |login| is from shownLogin().
export function takesInput(situation, entry, login = null) {
  return (
    mayAct(situation) &&
    entry.tab !== null &&
    !entry.tab.crashed &&
    !entry.tab.dialog &&
    login === null
  );
}

// Whether somebody who tries to use the page has to take control first.
export function needsControl({ action, isActing }) {
  return action === "take" && !isActing;
}
