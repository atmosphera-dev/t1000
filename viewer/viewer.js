// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Joins the views with the connection. The views do not know each other: each gets
// its part of the state, and tells here what the person wants.

import { readAddress } from "./address.js";
import { AddressView } from "./address_view.js";
import { Connection, socketAddress, takeToken } from "./connection.js";
import { PersonInput } from "./input.js";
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

const byId = (id) => document.getElementById(id);

let entry = null; // What is shown, see listEntries().
let pictures = null; // Of its tab, or null.
let watched = null; // That tab.
let failure = null; // What did not work in a tab, as {tab, message}.
let suffixes = null; // Null until they are here.

const connection = new Connection({
  url: socketAddress(location.href),
  token: takeToken(location, history, sessionStorage),
  name: "viewer",
});
const sessions = new Sessions({ connection, onChange: render });

const menu = new SessionMenu(byId("menu"), {
  onChoose(id) {
    entry = { ...entry, id };
    render(sessions.state);
  },
});
const status = new StatusView(byId("status"), {
  onHelp: () => act("take"),
  onGiveBack: () => {
    input.detach(); // What is held goes up before.
    act("giveBack");
  },
  onBlindfold: (on) => act(on ? "turnBlindfoldOn" : "turnBlindfoldOff"),
});
const addressView = new AddressView(byId("address"));
const page = new PageView(byId("page"), { onLeave: () => status.focus() });
const input = new PersonInput({
  connection,
  surface: page.surface,
  keyboard: page.keyboard,
  picture: () => pictures?.current ?? null,
  onFailed: ({ code, message }) => {
    // A lost connection says so itself.
    if (!["connection-lost", "not-connected"].includes(code)) {
      showFailure(message);
    }
  },
});

function act(action) {
  failure = null;
  sessions[action](entry.session.session);
}

// Until the next action. If the tab is gone, nobody needs to know.
function showFailure(message) {
  failure = { tab: watched, message };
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
  status.render(situation, failureOf(state));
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
    watch(tab?.tab ?? null);
  }
}

// What did not work, if it is about what is shown, or "".
function failureOf(state) {
  if (!state.isKnown || entry === null) {
    return "";
  }
  if (state.failure?.session === entry.session.session) {
    return state.failure.message;
  }
  return failure?.tab === entry.tab?.tab ? (failure?.message ?? "") : "";
}

function watch(tab) {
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
      onSize: (size) => page.setSize(size),
      onPicture: ({ image }) => page.draw(image),
      onEnd: (error) => error && showFailure(error.message),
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
