// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Joins the views with the connection. The views do not know each other: each gets
// its part of the state, and tells here what the person wants.

import { readAddress } from "./address.js";
import { AddressView } from "./address_view.js";
import { Connection, socketAddress, takeToken } from "./connection.js";
import { PersonInput } from "./input.js";
import { LostInput } from "./lost_input.js";
import { PageView } from "./page_view.js";
import { TabPictures } from "./pictures.js";
import { Sessions } from "./session.js";
import { SessionMenu } from "./session_menu.js";
import {
  chooseEntry,
  describeSituation,
  labelOf,
  listEntries,
  requestElsewhere,
  takesInput,
  titleOf,
  visibleSessions,
} from "./situation.js";
import { StatusView } from "./status_view.js";
import { readSuffixes } from "./suffixes.js";

// While somebody drags the edge of the window, there is no need for a picture of
// every size on the way.
const RESIZE_PAUSE_MS = 150;

const byId = (id) => document.getElementById(id);

let entry = null; // What is shown, see listEntries().
let pictures = null; // Of its tab, or null.
let watched = null; // That tab.
let problem = null; // Why there are no pictures of a tab, as {tab, message}.
let suffixes = null; // Null until they are here.

const connection = new Connection({
  url: socketAddress(location.href),
  token: takeToken(location, history, sessionStorage),
  name: "viewer",
});
const lostInput = new LostInput();
const sessionsBySubscription = new Map(); // Those that were ever watched.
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
    sessions.take(entry.session.session);
  },
  onGiveBack: () => letAgentSee("help.give-back", "giveBack"),
  onBlindfold: (on) =>
    on
      ? sessions.turnBlindfoldOn(entry.session.session)
      : letAgentSee("blindfold.off", "turnBlindfoldOff"),
});
const addressView = new AddressView(byId("address"));
const page = new PageView(byId("page"), {
  onLeave: () => status.focus(),
  onResize: resizeSoon,
  onUse() {
    // Who goes on has seen it. While they help, it counts when they give back.
    const { session, help } = entry?.session ?? {};
    if (!help?.isMine && lostInput.textFor(session)) {
      lostInput.forget(session);
      render(sessions.state);
    }
  },
});
const input = new PersonInput({
  connection,
  surface: page.surface,
  keyboard: page.keyboard,
  picture: () => pictures?.current ?? null,
  onFailed: noteLostInput,
});

function noteLostInput(failure) {
  // A lost connection says so itself.
  if (!["connection-lost", "not-connected"].includes(failure.code)) {
    lostInput.note(sessionsBySubscription.get(failure.subscription), failure);
    render(sessions.state);
  }
}

// Lets the agent see the page again, unless something the person did there got
// lost: then they hear of it, and decide.
async function letAgentSee(method, action) {
  const { session } = entry.session;
  const isDecided = () => lostInput.mayDo(method, session);
  input.detach(); // What is held goes up before.
  if (isDecided()) {
    await sessions[action](session, () => {
      // More may have got lost until now.
      const goesOn = isDecided();
      if (goesOn) {
        lostInput.forget(session);
      }
      return goesOn;
    });
  }
  render(sessions.state);
}

let resizing = null;

function resizeSoon(limits) {
  clearTimeout(resizing);
  resizing = setTimeout(() => pictures?.setLimits(limits), RESIZE_PAUSE_MS);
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
  const isOpen = takesInput(situation, entry);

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
  addressView.render(
    tab !== null && suffixes !== null ? readAddress(tab.url, suffixes) : null,
  );
  if (isOpen) {
    input.attach();
  } else {
    input.detach();
  }
  page.render({ kind: situation.kind, tab, takesInput: isOpen });
  if (state.isKnown || entry === null) {
    watch(tab?.tab ?? null, entry?.session.session);
  }
}

// What did not work, if it is about what is shown, or "".
function problemOf({ isKnown, failure }) {
  if (!isKnown || entry === null) {
    return "";
  }
  const { session } = entry.session;
  if (problem !== null && problem.tab === entry.tab?.tab) {
    return problem.message;
  }
  return (
    lostInput.textFor(session) ||
    (failure?.session === session ? failure.message : "")
  );
}

function watch(tab, session) {
  if (tab === watched) {
    return;
  }
  pictures?.stop();
  page.clear();
  watched = tab;
  pictures =
    tab &&
    new TabPictures({
      connection,
      tab,
      ...page.limits(),
      onSize: (size) => page.setSize(size),
      onPicture({ image, subscription }) {
        sessionsBySubscription.set(subscription, session);
        page.draw(image);
      },
      onEnd: (error) => {
        // Without an error the tab is gone, and the list says so.
        problem = error && { tab, message: error.message };
        render(sessions.state);
      },
    });
  pictures?.start();
}

async function loadSuffixes() {
  const answer = await fetch("public_suffix_list.dat");
  suffixes = readSuffixes(await answer.text());
  render(sessions.state);
}

loadSuffixes();
sessions.start();
connection.open();
