// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Joins the views with the connection. The views do not know each other: each gets
// its part of the state, and tells here what the person wants.

import { readAddress } from "./address.js";
import {
  AddressView,
  addressLines,
  addressTitle,
  certificateNote,
  wholeAddress,
} from "./address_view.js";
import {
  Connection,
  retryDelay,
  socketAddress,
  tabStorage,
  takeToken,
} from "./connection.js";
import { DialogView } from "./dialog_view.js";
import { PersonInput } from "./input.js";
import { LoginView } from "./login_view.js";
import { LostInput } from "./lost_input.js";
import { PageView } from "./page_view.js";
import { TabPictures } from "./pictures.js";
import { Sessions } from "./session.js";
import { SessionMenu } from "./session_menu.js";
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
} from "./situation.js";
import {
  SoundPlayer,
  TabSound,
  keepSoundChoice,
  lastingStorage,
  readSoundChoice,
} from "./sound.js";
import { SoundView } from "./sound_view.js";
import { StatusView } from "./status_view.js";
import { readSuffixes } from "./suffixes.js";

const byId = (id) => document.getElementById(id);

let entry = null; // What is shown, see listEntries().
let pictures = null; // Of its tab, or null.
let sound = null; // The same.
let watched = null; // That tab.
let drawn = null; // The number of the page on the screen, or null.
let problem = null; // Why there are no pictures of a tab, as {tab, message}.
let cancelledLogin = null; // The handle of one that the person did not answer.
let suffixes = null; // Null until they are here.
let wantsSound = readSoundChoice(lastingStorage());

const connection = new Connection({
  url: socketAddress(location.href),
  token: takeToken(location, history, tabStorage()),
  name: "viewer",
});
const lostInput = new LostInput();
const sessionsBySubscription = new Map(); // Those that were ever watched.
const tabsWithSound = new Set(); // Those that have played something.
const sessions = new Sessions({ connection, onChange: render });

const menu = new SessionMenu(byId("menu"), {
  onChoose(id) {
    entry = { ...entry, id };
    render(sessions.state);
  },
});
const status = new StatusView(byId("status"), {
  onHelp: () => {
    lostInput.forget(entry.session.session); // It is from before.
    cancelledLogin = null; // Perhaps the help is about that.
    sessions.take(entry.session.session);
  },
  onGiveBack: () => letAgentSee("help.give-back", "giveBack"),
  onBlindfold: (on) =>
    on
      ? sessions.turnBlindfoldOn(entry.session.session)
      : letAgentSee("blindfold.off", "turnBlindfoldOff"),
});
const player = new SoundPlayer();
const soundView = new SoundView(byId("sound"), {
  onTurn(on) {
    wantsSound = on;
    keepSoundChoice(lastingStorage(), on);
    sound?.turn(on);
  },
  onHide: () => status.focus(),
});
const addressView = new AddressView(byId("address"));
const page = new PageView(byId("page"), {
  onLeave: () => status.focus(),
  onResize: (limits) => pictures?.setLimits(limits),
  onUse() {
    // Who goes on has seen it. While they help, it counts when they give back.
    const { session, help } = entry?.session ?? {};
    if (!help?.isMine && lostInput.textFor(session)) {
      lostInput.forget(session);
      render(sessions.state);
    }
  },
});
const dialogView = new DialogView(byId("dialog"), {
  onAnswer(dialog, accept, text) {
    helpByUse();
    return sessions.answerDialog(
      entry.session.session,
      entry.tab.tab,
      dialog,
      accept,
      text,
    );
  },
  onMiss: () => noteLostInput({ subscription: null, code: "dialog-open" }),
  onDone: () => page.focus(),
});
const loginView = new LoginView(byId("login"), {
  onSignIn(login, user, password) {
    helpByUse();
    return sessions.answerLogin(
      entry.session.session,
      entry.tab.tab,
      login,
      user,
      password,
    );
  },
  onCancel({ login }) {
    cancelledLogin = login;
    render(sessions.state);
  },
  onMiss: () => noteLostInput({ subscription: null, code: "login-needed" }),
  // Not to the page: the rest of a password would go there.
  onDone: () => status.focus(),
});
const input = new PersonInput({
  connection,
  surface: page.surface,
  keyboard: page.keyboard,
  picture: () => pictures?.current ?? null,
  onFailed: noteLostInput,
  onUse: helpByUse,
});

// The person does something in the page. If the agent waits for help, that is it, and
// they can give back as soon as they are done.
async function helpByUse() {
  if (!takesRequestByUse(describeSituation(sessions.state, entry))) {
    return;
  }
  const before = cancelledLogin;
  if (await sessions.takeByUse(entry.session.session)) {
    // As with the button, but what they did has arrived first.
    cancelledLogin = stillCancelled(before, cancelledLogin);
    render(sessions.state);
  }
}

function noteLostInput(failure) {
  // A lost connection says so itself.
  if (!["connection-lost", "not-connected"].includes(failure.code)) {
    const session =
      failure.subscription === null
        ? entry?.session.session
        : sessionsBySubscription.get(failure.subscription);
    lostInput.note(session, failure);
    render(sessions.state);
  }
}

// Lets the agent see the page again, unless something the person did there got
// lost: then they hear of it, and decide. Only once all input has arrived or failed,
// or they would have to decide again for what comes a moment later.
async function letAgentSee(method, action) {
  const { session } = entry.session;
  input.detach(); // What is held goes up before.
  await sessions[action](session, () => {
    const goesOn = lostInput.mayDo(method, session);
    if (goesOn) {
      lostInput.forget(session);
    }
    return goesOn;
  });
  render(sessions.state);
}

function render(state) {
  const visible = visibleSessions(state);
  const entries = listEntries(visible);
  entry = chooseEntry(entries, {
    id: entry?.id,
    session: entry?.session.session,
  });
  const tab = entry?.tab ?? null;
  const situation = describeSituation(state, entry);
  const login = state.isKnown
    ? shownLogin(situation, tab, cancelledLogin)
    : null;
  const isOpen = takesInput(situation, entry, login);

  document.title = titleOf(visible);
  byId("elsewhere").textContent = requestElsewhere(
    visible,
    entry?.session.session,
  );
  menu.render(
    entries.map((one) => ({ id: one.id, label: labelOf(one, entry) })),
    entry?.id,
  );
  status.render(situation, problemOf(state));
  if (isOpen) {
    input.attach();
  } else {
    input.detach();
  }
  const isFromPage = page.hasKeyboard;
  page.render({ kind: situation.kind, tab, takesInput: isOpen });
  dialogView.render(state.isKnown ? (tab?.dialog ?? null) : null, {
    isAnswering: isAnswering(state, "dialog.answer", tab),
    isFromPage,
  });
  loginView.render(login, {
    isAnswering: isAnswering(state, "login.answer", tab),
    wasWrong: wasLoginWrong(state, tab),
    isFromPage,
  });
  watch(tab?.tab ?? null, entry?.session.session);
  showSound();
  showAddress(state);
}

function showSound() {
  soundView.render({ isShown: tabsWithSound.has(watched), isOn: wantsSound });
}

function showAddress(state) {
  const tab = entry?.tab ?? null;
  const picture = pictures?.current ?? null;
  const isChanging = tab !== null && isAddressChanging(state, tab, picture);
  addressView.render(
    addressTitle(tab, isChanging),
    tab?.url ? linesOf(tab.url) : [],
    certificateNote(tab, isChanging),
    isChanging,
  );
}

function linesOf(url) {
  const address = suffixes && readAddress(url, suffixes);
  return address ? addressLines(address) : wholeAddress(url);
}

// What did not work, if it is about what is shown, or "".
function problemOf(state) {
  const { isKnown, failure } = state;
  if (!isKnown || entry === null) {
    return "";
  }
  const { session } = entry.session;
  if (problem !== null && problem.tab === entry.tab?.tab) {
    return problem.message;
  }
  return (
    lostInput.textFor(session) ||
    (failure?.session === session && failure.code !== "wrong-login"
      ? failure.message
      : "")
  );
}

function watch(tab, session) {
  if (tab === watched) {
    return;
  }
  pictures?.stop();
  sound?.stop();
  page.clear();
  watched = tab;
  drawn = null;
  pictures =
    tab &&
    new TabPictures({
      connection,
      tab,
      ...page.limits(),
      onSize: (size) => page.setSize(size),
      onPicture({ image, subscription, document: shown }) {
        sessionsBySubscription.set(subscription, session);
        page.draw(image);
        if (shown !== drawn) {
          drawn = shown;
          showAddress(sessions.state);
        }
      },
      onEnd: (error) => {
        // Without an error the tab is gone, and the list says so.
        problem = error && { tab, message: error.message };
        render(sessions.state);
      },
    });
  pictures?.start();
  sound =
    tab &&
    new TabSound({
      connection,
      tab,
      player,
      isOn: wantsSound,
      hasPlayed: tabsWithSound.has(tab),
      onFirst() {
        tabsWithSound.add(tab);
        showSound();
      },
    });
  sound?.start();
}

// Without the list, addresses are shown in one piece.
async function loadSuffixes(failures = 0) {
  try {
    const answer = await fetch("public_suffix_list.dat");
    suffixes = readSuffixes(await answer.text());
  } catch {
    const again = failures + 1;
    setTimeout(() => loadSuffixes(again), retryDelay(again));
    return;
  }
  render(sessions.state);
}

// Before the page or a view takes them. A finger counts only once it goes up.
for (const kind of ["pointerdown", "pointerup", "keydown"]) {
  addEventListener(kind, () => player.allow(), { capture: true });
}
loadSuffixes();
sessions.start();
connection.open();
