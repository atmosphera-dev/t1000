// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";

import { TabPictures, readFrame } from "../../viewer/pictures.js";
import { FakeConnection, settle } from "./fake_connection.mjs";

const SIZE = { width: 640, height: 400, page_width: 1280, page_height: 800 };
const DOCUMENT = 7;

function frame(about, bytes) {
  const text = new TextEncoder().encode(JSON.stringify(about));
  const buffer = new ArrayBuffer(4 + text.length + bytes.length);
  new DataView(buffer).setUint32(0, text.length);
  new Uint8Array(buffer).set(text, 4);
  new Uint8Array(buffer).set(bytes, 4 + text.length);
  return buffer;
}

// Watches a tab. Pictures are decoded when the test says so.
class Watcher {
  connection = new FakeConnection();
  heard = [];
  closed = [];
  #decoding = [];

  constructor(more = {}) {
    this.pictures = new TabPictures({
      connection: this.connection,
      tab: "t-1",
      maxWidth: 640,
      onSize: (size) => this.heard.push(size),
      onPicture: ({ picture }) => this.heard.push(picture),
      onEnd: (error) => this.heard.push(["end", error?.code]),
      onProblem: ({ message }) => this.heard.push(message),
      decode: ([number], format) =>
        new Promise((resolve, reject) => {
          this.#decoding.push({ number, format, resolve, reject });
        }),
      ...more,
    });
  }

  async start(subscription = 1) {
    this.pictures.start();
    await this.connection.answer("pictures.subscribe", { subscription });
    this.connection.takeSent();
  }

  receive(picture, about = {}) {
    const all = {
      subscription: 1,
      picture,
      document: DOCUMENT,
      format: "jpeg",
      ...SIZE,
      ...about,
    };
    this.connection.tell("binary", frame(all, [picture]));
  }

  // The number of the picture whose decoding has ended.
  async decode(error) {
    const { number, format, resolve, reject } = this.#decoding.shift();
    assert.equal(format, "jpeg");
    if (error) {
      reject(new Error(error));
    } else {
      resolve({ close: () => this.closed.push(number) });
    }
    await settle();
    return number;
  }

  get decoding() {
    return this.#decoding.length;
  }

  // How often the next picture was asked for since the last look.
  asked() {
    const sent = this.connection.takeSent();
    assert.ok(sent.every(([method]) => method === "pictures.next"));
    return sent.length;
  }
}

test("takes a binary message apart", () => {
  const { about, bytes } = readFrame(frame({ picture: 7, é: "ü" }, [1, 2, 3]));
  assert.deepEqual(about, { picture: 7, é: "ü" });
  assert.deepEqual([...bytes], [1, 2, 3]);
});

test("subscribes, and asks for one more at the start", async () => {
  const { connection, pictures } = new Watcher();
  pictures.start();
  await connection.answer("pictures.subscribe", { subscription: 5 });
  assert.deepEqual(connection.sent, [
    [
      "pictures.subscribe",
      {
        tab: "t-1",
        formats: ["jpeg"],
        max_width: 640,
        max_height: undefined,
      },
    ],
    ["pictures.next", { subscription: 5 }],
  ]);
  assert.equal(pictures.current, null);
});

test("gives decoded pictures, and closes the one before", async () => {
  const watcher = new Watcher();
  await watcher.start();
  const size = { width: 640, height: 400, pageWidth: 1280, pageHeight: 800 };
  watcher.receive(1);
  assert.equal(watcher.asked(), 1);
  await watcher.decode();
  assert.deepEqual(watcher.heard, [size, 1]);
  const { image, ...current } = watcher.pictures.current;
  assert.deepEqual(current, {
    subscription: 1,
    picture: 1,
    document: DOCUMENT,
    ...size,
  });
  assert.deepEqual(watcher.closed, []);
  watcher.receive(2);
  await watcher.decode();
  assert.deepEqual(watcher.heard, [size, 1, 2]);
  assert.deepEqual(watcher.closed, [1]);
});

test("tells of a new size right before its first picture", async () => {
  const watcher = new Watcher();
  await watcher.start();
  watcher.receive(1);
  await watcher.decode();
  watcher.heard.length = 0;
  watcher.receive(2, { height: 200, page_height: 400 });
  assert.deepEqual(watcher.heard, []);
  await watcher.decode();
  assert.deepEqual(watcher.heard, [
    { width: 640, height: 200, pageWidth: 1280, pageHeight: 400 },
    2,
  ]);
});

test("leaves out pictures while it is slow, and asks for no more", async () => {
  const watcher = new Watcher();
  await watcher.start();
  watcher.receive(1);
  assert.equal(watcher.asked(), 1);
  watcher.receive(2);
  watcher.receive(3);
  watcher.receive(4);
  assert.equal(watcher.asked(), 0);
  assert.equal(watcher.decoding, 1);
  await watcher.decode();
  // One for each that came: 2, 3 and 4.
  assert.equal(watcher.asked(), 3);
  assert.equal(await watcher.decode(), 4);
  assert.deepEqual(watcher.heard.slice(1), [1, 4]);
  assert.equal(watcher.decoding, 0);
});

test("goes on after a picture that cannot be decoded", async () => {
  const watcher = new Watcher();
  await watcher.start();
  watcher.receive(1);
  watcher.receive(2);
  await watcher.decode("damaged");
  await watcher.decode();
  assert.equal(watcher.heard[0], "damaged");
  assert.equal(watcher.heard.at(-1), 2);
});

test("goes on after a picture that cannot be drawn", async () => {
  const drawn = [];
  const watcher = new Watcher({
    onPicture({ picture }) {
      drawn.push(picture);
      if (picture === 2) {
        throw new Error("no memory");
      }
    },
  });
  await watcher.start();
  for (const picture of [1, 2, 3]) {
    watcher.receive(picture);
    await watcher.decode();
  }
  assert.deepEqual(drawn, [1, 2, 3]);
  assert.ok(watcher.heard.includes("no memory"));
  assert.deepEqual(watcher.closed, [1, 2]); // Each when the next one came.
});

test("does not mind pictures of others", async () => {
  const watcher = new Watcher();
  watcher.pictures.start();
  watcher.receive(1);
  await watcher.connection.answer("pictures.subscribe", { subscription: 1 });
  watcher.receive(1, { subscription: 2 });
  watcher.connection.tell("message", "pictures.ended", { subscription: 2 });
  assert.equal(watcher.decoding, 0);
  assert.deepEqual(watcher.heard, []);
});

test("ends with the tab", async () => {
  const watcher = new Watcher();
  await watcher.start();
  watcher.receive(1);
  await watcher.decode();
  watcher.receive(2);
  watcher.connection.tell("message", "pictures.ended", { subscription: 1 });
  await watcher.decode();
  assert.deepEqual(watcher.heard.slice(1), [1, ["end", undefined]]);
  assert.deepEqual(watcher.closed, [1, 2]);
  assert.equal(watcher.pictures.current, null);
  assert.equal(watcher.connection.listeners, 0);
});

test("ends if T1000 refuses", async () => {
  const watcher = new Watcher();
  watcher.pictures.start();
  await watcher.connection.refuse("pictures.subscribe", "unknown-tab");
  assert.deepEqual(watcher.heard, [["end", "unknown-tab"]]);
  assert.equal(watcher.connection.listeners, 0);
});

test("changes the size of the pictures", async () => {
  const watcher = new Watcher();
  const { connection, pictures } = watcher;
  pictures.start();
  connection.takeSent();
  // Before T1000 has answered, which it does for the size of the start.
  pictures.setLimits({ maxWidth: 320, maxHeight: 200 });
  assert.deepEqual(connection.takeSent(), []);
  await connection.answer("pictures.subscribe", { subscription: 1 });
  const change = (max_width, max_height) => [
    "pictures.change",
    { subscription: 1, max_width, max_height },
  ];
  assert.deepEqual(connection.takeSent(), [
    change(320, 200),
    ["pictures.next", { subscription: 1 }],
  ]);
  pictures.setLimits({ maxWidth: 100 });
  assert.deepEqual(connection.takeSent(), [change(100, undefined)]);
  pictures.setLimits({ maxWidth: 100 });
  assert.deepEqual(connection.takeSent(), []);
  // It also holds for the next connection.
  await connection.change("lost");
  pictures.setLimits({ maxWidth: 50 });
  await connection.change("open");
  const [[method, wishes]] = connection.takeSent();
  assert.equal(method, "pictures.subscribe");
  assert.equal(wishes.max_width, 50);
});

test("waits for the next T1000 if this one is about to stop", async () => {
  const watcher = new Watcher();
  watcher.pictures.start();
  await watcher.connection.refuse("pictures.subscribe", "shutting-down");
  assert.deepEqual(watcher.heard, []);
  watcher.connection.takeSent();
  await watcher.connection.change("lost");
  await watcher.connection.change("open");
  assert.equal(watcher.connection.takeSent()[0][0], "pictures.subscribe");
});

test("stops in the middle of a picture", async () => {
  const watcher = new Watcher();
  await watcher.start();
  watcher.receive(1);
  watcher.asked();
  watcher.pictures.stop();
  assert.deepEqual(watcher.connection.takeSent(), [
    ["pictures.unsubscribe", { subscription: 1 }],
  ]);
  await watcher.decode();
  assert.deepEqual(watcher.heard, []);
  assert.deepEqual(watcher.closed, [1]);
});

test("stops before it has a subscription", async () => {
  const { connection, pictures } = new Watcher();
  pictures.start();
  pictures.stop();
  connection.takeSent();
  await connection.answer("pictures.subscribe", { subscription: 1 });
  assert.deepEqual(connection.takeSent(), [
    ["pictures.unsubscribe", { subscription: 1 }],
  ]);
});

test("can be stopped by those who get the pictures", async () => {
  for (const callback of ["onSize", "onPicture"]) {
    const heard = [];
    const watcher = new Watcher({
      onPicture: () => heard.push("onPicture"),
      [callback]: () => {
        heard.push(callback);
        watcher.pictures.stop();
      },
    });
    await watcher.start();
    watcher.receive(1);
    watcher.receive(2);
    await watcher.decode();
    assert.deepEqual(heard, [callback]);
    assert.deepEqual(watcher.closed, [1]);
    assert.equal(watcher.decoding, 0);
  }
});

test("subscribes again after the connection was lost", async () => {
  const watcher = new Watcher();
  await watcher.start();
  watcher.receive(1);
  await watcher.decode();
  await watcher.connection.change("lost");
  // It can still be seen, but T1000 does not know it any more.
  assert.equal(watcher.pictures.current, null);
  assert.deepEqual(watcher.closed, []);
  // Another T1000 may use the same number.
  await watcher.connection.change("open");
  await watcher.connection.answer("pictures.subscribe", { subscription: 1 });
  assert.equal(watcher.pictures.current, null);
  watcher.receive(1);
  await watcher.decode();
  assert.equal(watcher.pictures.current.picture, 1);
  assert.deepEqual(watcher.heard.slice(1), [1, 1]);
});

test("waits for a connection that is not there yet", async () => {
  const watcher = new Watcher();
  watcher.connection.state = "connecting";
  watcher.pictures.start();
  assert.deepEqual(watcher.connection.sent, []);
  await watcher.connection.change("open");
  assert.equal(watcher.connection.sent[0][0], "pictures.subscribe");
  // Losing it again before the answer is not the end.
  await watcher.connection.change("lost");
  assert.deepEqual(watcher.heard, []);
});
