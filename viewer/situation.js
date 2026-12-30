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

function isWaiting({ help }) {
  return help !== null && help.helper === null;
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
  action: null, // "help" or "give-back"
  blindfold: null, // Whether it is on, or null if it is of no interest.
  // The person has asked for this already, and it has not happened yet. What the
  // state shows has happened, also if the answer of T1000 is still on its way.
  isActing: false, // |action|
  isTurning: false, // The other setting of |blindfold|.
};

const METHODS = { help: "help.take", "give-back": "help.give-back" };

const CAN_ACT = "You can watch, and click or type in the page at any time.";
const HAS_CRASHED =
  "Its page has crashed. You can click and type again once it has opened an " +
  "address.";
const DID_NOT_LOAD = "The last address did not load. " + CAN_ACT;
const AFTER_WITHDRAWAL =
  "It withdrew its request and goes on by itself. " + CAN_ACT;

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

function describeSession({ help, blindfold, hasWithdrawn }, tab) {
  if (help === null) {
    return {
      kind: "watching",
      title: hasWithdrawn
        ? "The agent no longer needs help"
        : "The agent is working",
      text: blindfold
        ? "It sees nothing of this session until you take the blindfold off."
        : tab?.crashed
          ? HAS_CRASHED
          : hasWithdrawn
            ? AFTER_WITHDRAWAL
            : (tab?.loadError ?? null) !== null
              ? DID_NOT_LOAD
              : CAN_ACT,
      // Without this, nobody could end one that is left over.
      blindfold: blindfold || null,
    };
  }
  if (help.isMine) {
    return {
      kind: "helping",
      title: "You are helping",
      reason: help.reason,
      text: blindfold
        ? "The agent waits and sees nothing until you give back."
        : "The agent waits and can see the page.",
      blindfold,
      action: "give-back",
    };
  }
  if (help.helper !== null) {
    return {
      kind: "other",
      title: "Somebody else is helping",
      reason: help.reason,
      text: "You can watch until they give back.",
    };
  }
  return {
    kind: "asked",
    title: "The agent needs your help",
    reason: help.reason,
    action: "help",
  };
}

// What is going on, for the entry that is shown. |kind| is "connecting", "lost",
// "refused", "empty", "watching", "asked", "helping" or "other".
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
    // Who still gives back one request does not take the next.
    isActing:
      now.action !== null &&
      (isPending(METHODS[now.action]) || isPending("help.give-back")),
    isTurning:
      now.blindfold !== null &&
      isPending(now.blindfold ? "blindfold.off" : "blindfold.on"),
  };
}

// Whether the person takes the request for help by using the page. Whoever does what
// the agent waits for is helping, also without the button.
export function takesRequestByUse({ action, isActing }) {
  return action === "help" && !isActing;
}

// Whether the address of |tab| may be another one than that of the page on the
// screen. |picture| shows it, or is null.
export function isAddressChanging({ isBehind }, tab, picture) {
  return isBehind || (picture !== null && picture.document !== tab.document);
}

// The login to ask the person for, or null. |cancelled| is one that they do not want
// to answer: then they see what the browser shows without it. Nor is it for somebody
// who only watches while another person helps.
export function shownLogin({ kind }, tab, cancelled) {
  const login = tab?.login ?? null;
  const isTheirs = kind !== "other" && login?.login !== cancelled;
  return isTheirs ? login : null;
}

// The login that stays cancelled now that the person has taken a request for help, which
// may be about it. |before| is the one that was cancelled when they began to: if they
// have cancelled another one since, they do not want that again.
export function stillCancelled(before, now) {
  return now === before ? null : now;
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

// Whether what the person does goes to the page. |login| is from shownLogin(). Not while they let the agent see
// it again: what they type then is not for the agent.
export function takesInput(situation, entry, login = null) {
  const { kind, action, blindfold, isActing, isTurning } = situation;
  const isShowing =
    (action === "give-back" && isActing) || (blindfold === true && isTurning);
  return (
    ["watching", "asked", "helping"].includes(kind) &&
    entry.tab !== null &&
    !entry.tab.crashed &&
    !entry.tab.dialog &&
    login === null &&
    !isShowing
  );
}
