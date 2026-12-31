// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The smallest page that uses all modules of the viewer: it shows the first tab of
// the first session. The test looks at window.viewer.
import { readAddress } from "/viewer/address.js";
import { Connection, takeToken } from "/viewer/connection.js";
import { PersonInput } from "/viewer/input.js";
import { TabPictures } from "/viewer/pictures.js";
import { Sessions } from "/viewer/session.js";
import { readSuffixes } from "/viewer/suffixes.js";
import { LIST } from "/tests/suffix_list.mjs";

const byId = (id) => document.getElementById(id);
const surface = byId("surface");
const drawing = surface.getContext("2d", { willReadFrequently: true });
const suffixes = readSuffixes(LIST);

const connection = new Connection({
  url: new URLSearchParams(location.search).get("api"),
  token: takeToken(location, history, sessionStorage),
  name: "test page",
});

const viewer = {
  state: null,
  shown: null, // What is known of the picture on the screen.
  ended: [], // Tabs that were watched to their end.
  failures: [],
  until,
  colorAt,
  placeOf,
  setLimits: (limits) => pictures.setLimits(limits),
};
window.viewer = viewer;

// Promises that |test| is true at some time, now or after something has changed.
const waiting = new Set();
function until(test) {
  return new Promise((resolve) => {
    waiting.add({ test, resolve });
    changed();
  });
}

function changed() {
  for (const one of [...waiting]) {
    if (one.test(viewer)) {
      waiting.delete(one);
      one.resolve(true);
    }
  }
}

// Both take a place of the watched page, in its CSS pixels.
function colorAt(x, y) {
  const { width, height, pageWidth, pageHeight } = viewer.shown;
  const at = [(x * width) / pageWidth, (y * height) / pageHeight];
  return [
    ...drawing.getImageData(...at.map(Math.floor), 1, 1).data.slice(0, 3),
  ];
}

function placeOf(x, y) {
  const { left, top } = surface.getBoundingClientRect();
  return {
    x: left + 3 + (x * 480) / viewer.shown.pageWidth,
    y: top + 3 + (y * 300) / viewer.shown.pageHeight,
  };
}

let pictures = null;
let watched = null;

const input = new PersonInput({
  connection,
  surface,
  keyboard: byId("keyboard"),
  picture: () => pictures?.current ?? null,
  onFailed: (failure) => {
    viewer.failures.push(failure);
    changed();
  },
});

function watch(tab) {
  if (tab === watched) {
    return;
  }
  pictures?.stop();
  watched = tab;
  pictures =
    tab &&
    new TabPictures({
      connection,
      tab,
      maxWidth: 640,
      onSize: ({ width, height }) => Object.assign(surface, { width, height }),
      onPicture: ({ image, ...picture }) => {
        drawing.drawImage(image, 0, 0);
        viewer.shown = picture;
        changed();
      },
      onEnd: () => {
        viewer.ended.push(tab);
        changed();
      },
    });
  pictures?.start();
}

function fill(list, lines) {
  list.replaceChildren(
    ...lines.map((line) => {
      const item = document.createElement("li");
      item.textContent = line;
      return item;
    }),
  );
}

function render(state) {
  viewer.state = state;
  const [session] = state.sessions;
  const tab = session?.tabs[0];
  fill(
    byId("sessions"),
    state.sessions.map(({ name, control }) => `${name}: ${control?.reason}`),
  );
  const address = tab && readAddress(tab.url, suffixes);
  fill(byId("address"), [
    address?.host ?? "",
    address?.path.text ?? "",
    ...(address?.query ?? []).map(
      ({ name, value }) => `${name.text} = ${value?.text}`,
    ),
  ]);
  if (session?.control?.isMine) {
    input.attach();
  } else {
    input.detach();
  }
  if (state.isKnown) {
    watch(tab?.tab ?? null);
  }
  changed();
}

const sessions = new Sessions({ connection, onChange: render });
const onClick = (id, act) =>
  byId(id).addEventListener("click", () =>
    act(viewer.state.sessions[0].session),
  );
onClick("take", (session) => sessions.takeControl(session));
onClick("give", (session) => {
  input.detach();
  sessions.giveControl(session);
});
onClick("blindfold-on", (session) => sessions.turnBlindfoldOn(session));
onClick("blindfold-off", (session) => sessions.turnBlindfoldOff(session));

sessions.start();
connection.open();
