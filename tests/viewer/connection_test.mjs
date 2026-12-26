// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";

import {
  Connection,
  retryDelay,
  socketAddress,
  takeToken,
} from "../../viewer/connection.js";
import { settle } from "./fake_connection.mjs";

const HELLO = { version: 0, caller: "viewer #1" };

// Like the browser's sessionStorage.
class FakeStorage {
  #items = new Map();

  getItem(key) {
    return this.#items.get(key) ?? null;
  }

  setItem(key, value) {
    this.#items.set(key, value);
  }
}

class FakeSocket {
  sent = [];
  isClosed = false;

  send(text) {
    this.sent.push(JSON.parse(text));
  }

  close() {
    this.isClosed = true;
  }

  async receive(message) {
    this.onmessage({ data: JSON.stringify(message) });
    await settle();
  }

  async answer(result) {
    await this.receive({ id: this.sent.at(-1).id, result });
  }

  async refuse(code) {
    const error = { code: -32000, message: "No.", data: { code } };
    await this.receive({ id: this.sent.at(-1).id, error });
  }

  async end() {
    this.onclose({});
    await settle();
  }
}

function connect() {
  const sockets = [];
  const heard = [];
  const connection = new Connection({
    url: "ws://localhost:1/api",
    token: "secret",
    name: "viewer",
    makeSocket: () => {
      sockets.push(new FakeSocket());
      return sockets.at(-1);
    },
  });
  connection.listen({
    changed: (state) => heard.push(state),
    event: (...event) => heard.push(event),
    message: (...message) => heard.push(message),
    binary: (buffer) => heard.push(buffer),
  });
  connection.open();
  sockets[0].onopen({});
  return { connection, sockets, heard };
}

async function connected() {
  const all = connect();
  await all.sockets[0].answer(HELLO);
  all.heard.length = 0;
  return all;
}

test("takes the token out of the address bar", () => {
  const cases = [
    ["#token=0f3a", "0f3a", "/v/?a=1"],
    ["#token=a%2Bb%26c", "a+b&c", "/v/?a=1"],
    ["#token=a+b=%", "a+b=%", "/v/?a=1"],
    ["#x=1&token=0f&y", "0f", "/v/?a=1#x=1&y"],
  ];
  for (const [hash, token, left] of cases) {
    const replaced = [];
    const history = { state: 7, replaceState: (...all) => replaced.push(all) };
    const location = { pathname: "/v/", search: "?a=1", hash };
    const storage = new FakeStorage();
    assert.equal(takeToken(location, history, storage), token);
    assert.deepEqual(replaced, [[7, "", left]]);
    // The same page, loaded again.
    const again = { ...location, hash: "" };
    assert.equal(takeToken(again, history, storage), token);
  }
});

test("leaves a token in the address that it cannot store", () => {
  const location = { pathname: "/", search: "", hash: "#token=0f3a" };
  const full = {
    setItem() {
      throw new Error("QuotaExceededError");
    },
  };
  // The history would throw as well: nothing may be taken out of the address.
  for (const storage of [full, null]) {
    assert.equal(takeToken(location, {}, storage), "0f3a");
  }
  assert.equal(takeToken({ ...location, hash: "" }, {}, null), "");
});

test("leaves an address without a token alone", () => {
  const location = { pathname: "/", search: "", hash: "#x" };
  assert.equal(takeToken(location, {}, new FakeStorage()), "");
});

test("finds the WebSocket beside the page", () => {
  const cases = {
    "http://127.0.0.1:4000/": "ws://127.0.0.1:4000/api",
    "http://127.0.0.1:4000/index.html?a#b": "ws://127.0.0.1:4000/api",
    "https://box.lan/t1000/": "wss://box.lan/t1000/api",
  };
  for (const [page, socket] of Object.entries(cases)) {
    assert.equal(socketAddress(page), socket);
  }
});

test("waits longer after each failure, up to a limit", () => {
  assert.deepEqual(
    [1, 2, 3, 5, 6, 100].map(retryDelay),
    [500, 1000, 2000, 8000, 10000, 10000],
  );
});

test("tells nothing to a listener that another one has just ended", async () => {
  const { connection, sockets } = connect();
  const heard = [];
  const added = { changed: (state) => heard.push(`added ${state}`) };
  connection.listen({
    changed: () => {
      endSecond();
      connection.listen(added);
    },
  });
  const endSecond = connection.listen({
    changed: (state) => heard.push(`second ${state}`),
  });
  await sockets[0].answer(HELLO);
  assert.deepEqual(heard, []);
  connection.close();
  assert.deepEqual(heard, ["added closed"]);
});

test("says hello as a person", async () => {
  const { connection, sockets, heard } = connect();
  assert.deepEqual(sockets[0].sent, [
    {
      jsonrpc: "2.0",
      id: 1,
      method: "hello",
      params: {
        versions: [0],
        name: "viewer",
        kind: "person",
        token: "secret",
      },
    },
  ]);
  assert.equal(connection.state, "connecting");
  await sockets[0].answer(HELLO);
  assert.deepEqual(heard, ["connecting", "open"]);
  assert.equal(connection.caller, "viewer #1");
});

test("gives each call its answer, in any order", async () => {
  const { connection, sockets } = await connected();
  const one = assert.rejects(connection.call("one", { a: 1 }), {
    code: "no-tab",
    message: "No.",
    details: { c: 3 },
  });
  const two = connection.call("two");
  const [, first, second] = sockets[0].sent;
  assert.deepEqual([first.method, first.params], ["one", { a: 1 }]);
  await sockets[0].receive({ id: second.id, result: { b: 2 } });
  await sockets[0].receive({
    id: first.id,
    error: {
      code: -32000,
      message: "No.",
      data: { code: "no-tab", details: { c: 3 } },
    },
  });
  assert.deepEqual(await two, { b: 2 });
  await one;
});

test("sends notes without an ID", async () => {
  const { connection, sockets } = await connected();
  assert.equal(connection.notify("pictures.next", { subscription: 1 }), true);
  assert.deepEqual(sockets[0].sent.at(-1), {
    jsonrpc: "2.0",
    method: "pictures.next",
    params: { subscription: 1 },
  });
});

test("passes on events, messages and pictures in their order", async () => {
  const { sockets, heard } = await connected();
  const picture = new ArrayBuffer(4);
  await sockets[0].receive({
    method: "event",
    params: { name: "tab.opened", data: { tab: "t" } },
  });
  sockets[0].onmessage({ data: picture });
  await sockets[0].receive({
    method: "pictures.ended",
    params: { subscription: 1 },
  });
  assert.deepEqual(heard, [
    ["tab.opened", { tab: "t" }],
    picture,
    ["pictures.ended", { subscription: 1 }],
  ]);
  assert.equal(sockets[0].binaryType, "arraybuffer");
});

test("connects again after a loss", async (t) => {
  const { connection, sockets, heard } = await connected();
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const call = connection.call("session.list");
  sockets[0].onclose({});
  await assert.rejects(call, { code: "connection-lost" });
  assert.equal(connection.state, "lost");
  assert.equal(connection.caller, null);
  assert.equal(connection.notify("pictures.next"), false);
  await assert.rejects(connection.call("session.list"), {
    code: "not-connected",
  });

  // The next one does not work either.
  t.mock.timers.tick(500);
  assert.equal(sockets.length, 2);
  await sockets[1].end();
  t.mock.timers.tick(999);
  assert.equal(sockets.length, 2);
  t.mock.timers.tick(1);
  assert.equal(sockets.length, 3);
  sockets[2].onopen({});
  await sockets[2].answer({ ...HELLO, caller: "viewer #2" });
  assert.deepEqual(heard, ["lost", "open"]);
  assert.equal(connection.caller, "viewer #2");

  // It worked, so the next wait is short again.
  await sockets[2].end();
  t.mock.timers.tick(500);
  assert.equal(sockets.length, 4);
});

test("does not try again after a refusal", async (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const { connection, sockets } = connect();
  await sockets[0].refuse("wrong-token");
  await sockets[0].end();
  assert.equal(connection.state, "refused");
  assert.equal(connection.problem.code, "wrong-token");
  t.mock.timers.tick(60000);
  assert.equal(sockets.length, 1);
});

test("tries again if T1000 is about to stop", async (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const { connection, sockets } = connect();
  await sockets[0].refuse("shutting-down");
  assert.equal(connection.state, "lost");
  t.mock.timers.tick(500);
  assert.equal(sockets.length, 2);
});

test("stays closed", async (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const { connection, sockets, heard } = await connected();
  const call = connection.call("session.list");
  connection.close();
  await assert.rejects(call, { code: "connection-lost" });
  assert.equal(sockets[0].isClosed, true);
  await sockets[0].receive({ method: "event", params: { name: "late" } });
  await sockets[0].end();
  t.mock.timers.tick(60000);
  assert.deepEqual(heard, ["closed"]);
  assert.equal(sockets.length, 1);
});

test("stops trying when it is closed", async (t) => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const { connection, sockets } = await connected();
  await sockets[0].end();
  connection.close();
  t.mock.timers.tick(60000);
  assert.equal(sockets.length, 1);
  assert.equal(connection.state, "closed");
});

test("does not tell a listener that has left", async () => {
  const { connection, sockets } = await connected();
  const heard = [];
  const stop = connection.listen({ event: (name) => heard.push(name) });
  await sockets[0].receive({ method: "event", params: { name: "one" } });
  stop();
  await sockets[0].receive({ method: "event", params: { name: "two" } });
  assert.deepEqual(heard, ["one"]);
});
