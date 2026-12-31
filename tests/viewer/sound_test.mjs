// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";

import {
  Schedule,
  SoundPlayer,
  TabSound,
  keepSoundChoice,
  readSamples,
  readSoundChoice,
} from "../../viewer/sound.js";
import { FakeConnection } from "./fake_connection.mjs";

const RATE = 48000;
const FRAMES = 480; // 10 ms.
const PIECE = FRAMES / RATE;

function near(actual, expected, message) {
  assert.ok(
    Math.abs(actual - expected) < 1e-4,
    `${message ?? ""} ${actual} is not ${expected}`,
  );
}

// 16-bit samples, the low byte first.
function pack(numbers) {
  const bytes = new Uint8Array(numbers.length * 2);
  const view = new DataView(bytes.buffer);
  numbers.forEach((number, i) => view.setInt16(2 * i, number, true));
  return bytes;
}

test("reads samples that take turns, wherever they lie", () => {
  const packed = pack([0, 32767, -32767, 16384]);
  const bytes = new Uint8Array([9, ...packed]).subarray(1);
  const [left, right] = readSamples({ channels: 2, frames: 2 }, bytes);
  assert.deepEqual([...left], [0, -1]);
  assert.equal(right[0], 1);
  near(right[1], 0.5);
});

// Pieces that come |late| seconds after they were played, one after the other.
class Arrivals {
  time = 1000; // The session's clock is another one.
  schedule = new Schedule(RATE);
  #end = 0;

  // How long after it was played each one is heard, or null.
  come(count, late = () => 0, drift = 0) {
    const delays = [];
    for (let i = 0; i < count; ++i) {
      const now = (this.time - 1000) * (1 + drift) + 5 + late(i);
      const place = this.schedule.place(now, this.time, FRAMES);
      if (place) {
        assert.ok(place.at > this.#end - 1e-6, "two are heard at once");
        this.#end = place.at + PIECE;
      }
      delays.push(place && place.at - ((this.time - 1000) * (1 + drift) + 5));
      this.time += PIECE;
    }
    return delays;
  }
}

test("plays pieces one after the other, a little later", () => {
  const schedule = new Schedule(RATE);
  const first = schedule.place(5, 1000, FRAMES);
  assert.equal(first.follows, false);
  near(first.at, 5.07);
  for (let i = 1; i < 1000; ++i) {
    // The time is not exact, but there is no gap between samples.
    const wobble = i % 2 ? 0.002 : -0.002;
    const next = schedule.place(5 + i * PIECE, 1000 + i * PIECE + wobble, 480);
    assert.equal(next.follows, true);
    assert.equal(
      Math.round(next.at * RATE),
      Math.round(first.at * RATE) + i * 480,
    );
  }
});

test("keeps the length of a gap", () => {
  const arrivals = new Arrivals();
  arrivals.come(10);
  arrivals.time += 0.3;
  const place = arrivals.schedule.place(5.4, arrivals.time, FRAMES);
  assert.equal(place.follows, false);
  near(place.at, 5.47);
});

test("keeps a short silence, however long the pieces are", () => {
  const schedule = new Schedule(RATE);
  const length = 0.04;
  const first = schedule.place(5, 1000, length * RATE);
  const second = schedule.place(5.05, 1000 + length + 0.01, length * RATE);
  assert.equal(second.follows, false);
  near(second.at, first.at + length + 0.01);
  const third = schedule.place(5.09, 1000 + 2 * length + 0.012, length * RATE);
  assert.equal(third.follows, true, "2 ms are rounding");
  // Nor is a whole piece left out because its time is a little early.
  const early = schedule.place(5.12, 1000 + 3 * length + 0.002, length * RATE);
  assert.equal(early.follows, true);
  near(early.at, third.at + length);
});

test("leaves out what comes too late, and is on time again", () => {
  const arrivals = new Arrivals();
  arrivals.come(100);
  // Nothing for 300 ms, and then all at once.
  const delays = arrivals.come(100, (i) => Math.max(0, 0.3 - i * PIECE));
  assert.deepEqual(delays.slice(0, 23), Array(23).fill(null));
  delays.slice(24).forEach((delay) => near(delay, 0.07));
});

test("gets used to a slower network, but not to more than it needs", () => {
  const arrivals = new Arrivals();
  arrivals.come(100);
  const slower = arrivals.come(200, () => 0.15);
  slower.slice(120).forEach((delay) => near(delay, 0.22));
  const quick = arrivals.come(200);
  quick.slice(60).forEach((delay) => near(delay, 0.07));
});

test("begins anew after a pause, as the clocks may have moved", () => {
  for (const late of [-0.5, 0.5]) {
    const arrivals = new Arrivals();
    arrivals.come(100);
    arrivals.time += 3600;
    const delays = arrivals.come(100, () => late);
    delays.forEach((delay) => near(delay, late + 0.07));
  }
});

test("does not fall behind when the clocks differ", () => {
  for (const drift of [0.001, -0.001]) {
    const arrivals = new Arrivals();
    const delays = arrivals.come(60000, () => 0, drift); // Ten minutes.
    const left = delays.filter((delay) => delay === null).length;
    assert.ok(left < 600, `${left} pieces were left out`);
    for (const delay of delays) {
      assert.ok(delay === null || (delay >= 0 && delay < 0.15), `${delay}`);
    }
  }
});

// Web Audio without a browser: render() computes what would be heard.
class FakeContext {
  currentTime = 0;
  state = "running";
  destination = {};
  resumed = 0;
  gains = [];
  sources = [];

  constructor(sampleRate) {
    this.sampleRate = sampleRate;
  }

  resume() {
    ++this.resumed;
  }

  close() {
    this.state = "closed";
  }

  createGain() {
    const events = [];
    const node = {
      isConnected: false,
      connect: () => (node.isConnected = true),
      disconnect: () => (node.isConnected = false),
      events,
      gain: {
        setValueAtTime: (value, at) => events.push({ value, at }),
        linearRampToValueAtTime: (value, at) =>
          events.push({ value, at, isRamp: true }),
        cancelScheduledValues(from) {
          while (events.at(-1)?.at >= from) {
            events.pop();
          }
        },
      },
    };
    this.gains.push(node);
    return node;
  }

  createBuffer(channels, frames) {
    const lists = Array(channels).fill(new Float32Array(frames));
    return { lists, copyToChannel: (list, i) => (lists[i] = list) };
  }

  createBufferSource() {
    const source = {
      connect: (node) => (source.node = node),
      start: (at) =>
        this.sources.push({ ...source, at, buffer: source.buffer }),
    };
    return source;
  }

  #gainAt(events, time) {
    let before = { value: 1, at: 0 };
    for (const event of events) {
      if (event.at > time) {
        return event.isRamp
          ? before.value +
              ((event.value - before.value) * (time - before.at)) /
                (event.at - before.at)
          : before.value;
      }
      before = event;
    }
    return before.value;
  }

  // The first channel until |end|, in seconds.
  render(end) {
    const heard = new Float32Array(Math.round(end * this.sampleRate));
    for (const { at, buffer, node } of this.sources) {
      const start = Math.round(at * this.sampleRate);
      buffer.lists[0].forEach((sample, i) => {
        const time = (start + i) / this.sampleRate;
        if (node.isConnected && start + i < heard.length) {
          heard[start + i] += sample * this.#gainAt(node.events, time);
        }
      });
    }
    return heard;
  }
}

class Listener {
  contexts = [];
  now = 0;
  played = 0; // Pieces.
  player = new SoundPlayer((rate) => {
    const context = new FakeContext(rate);
    this.contexts.push(context);
    return context;
  });

  // Loud from the first sample to the last, so every sudden end would be heard.
  play(count = 1, more = {}) {
    for (let i = 0; i < count; ++i) {
      const about = {
        time_us: 7e6 + 1e4 * this.played++,
        rate: RATE,
        channels: 1,
        frames: FRAMES,
        ...more,
      };
      this.player.play(about, pack(Array(FRAMES).fill(32767)));
      this.pass(PIECE);
    }
  }

  pass(time) {
    this.now += time;
    for (const context of this.contexts) {
      context.currentTime += time;
    }
  }
}

function loudest(steps) {
  let most = 0;
  for (let i = 1; i < steps.length; ++i) {
    most = Math.max(most, Math.abs(steps[i] - steps[i - 1]));
  }
  return most;
}

test("plays nothing before a click, and then what comes from now on", () => {
  const listener = new Listener();
  listener.play(30);
  assert.equal(listener.contexts.length, 0);
  listener.player.allow();
  listener.player.allow();
  // At once, because some browsers want it during the click.
  assert.equal(listener.contexts.length, 1);
  listener.play(20);
  const [context] = listener.contexts;
  assert.equal(context.sources.length, 20);
  near(context.sources[0].at, 0.07);
});

test("is ready for sound that comes after the click", () => {
  const listener = new Listener();
  listener.player.allow();
  assert.equal(listener.contexts.length, 0);
  listener.play();
  assert.equal(listener.contexts[0].sources.length, 1);
});

test("goes from one piece to the next as if they were one", () => {
  const listener = new Listener();
  listener.player.allow();
  listener.play(50);
  const heard = listener.contexts[0].render(0.7);
  const start = Math.round(listener.contexts[0].sources[0].at * RATE);
  const end = start + 50 * FRAMES;
  assert.ok(heard.slice(0, start).every((sample) => sample === 0));
  assert.ok(
    heard.slice(start + 192, end - 192).every((sample) => sample === 1),
  );
  assert.ok(heard.slice(end).every((sample) => sample === 0));
  assert.ok(loudest(heard) < 0.01);
});

test("takes up a gap without a click", () => {
  const listener = new Listener();
  listener.player.allow();
  listener.play(20);
  listener.played += 15; // They never come.
  listener.pass(15 * PIECE);
  listener.play(20);
  const heard = listener.contexts[0].render(0.8);
  assert.ok(loudest(heard) < 0.01);
  assert.equal(heard[Math.round(0.35 * RATE)], 0);
  assert.equal(heard[Math.round(0.55 * RATE)], 1);
});

test("does not take back what the browser has computed already", () => {
  const listener = new Listener();
  listener.player.allow();
  listener.play(10);
  // The next one is only just in time.
  listener.pass(0.065);
  listener.play(10);
  const [{ gains, sources }] = listener.contexts;
  const heard = listener.contexts[0].render(0.4);
  assert.equal(gains.length, 1);
  assert.ok(loudest(heard) < 0.01);
  near(heard[Math.round(sources[10].at * RATE)], 0);
});

test("goes silent at once, and may go on", () => {
  const listener = new Listener();
  listener.player.stop();
  listener.player.allow();
  listener.play(20);
  listener.player.stop();
  const [first] = listener.contexts;
  assert.equal(first.state, "closed");
  assert.ok(first.render(1).every((sample) => sample === 0));
  listener.play(1);
  assert.equal(listener.contexts.length, 2);
});

test("takes another rate", () => {
  const listener = new Listener();
  listener.player.allow();
  listener.play();
  listener.play(1, { rate: 44100 });
  assert.deepEqual(
    listener.contexts.map(({ sampleRate, state }) => [sampleRate, state]),
    [
      [48000, "closed"],
      [44100, "running"],
    ],
  );
});

test("lets a click wake up a browser that has not begun", () => {
  const listener = new Listener();
  listener.player.allow();
  listener.play(3);
  const [context] = listener.contexts;
  listener.player.allow();
  assert.equal(context.resumed, 0);
  context.state = "suspended";
  listener.player.allow();
  assert.equal(context.resumed, 1);
  // What was to be played before is old.
  assert.ok(context.render(1).every((sample) => sample === 0));
  listener.play();
  assert.ok(context.render(1).some((sample) => sample === 1));
});

function frame(subscription) {
  const text = new TextEncoder().encode(JSON.stringify({ subscription }));
  const buffer = new ArrayBuffer(4 + text.length + 2);
  new DataView(buffer).setUint32(0, text.length);
  new Uint8Array(buffer).set(text, 4);
  return buffer;
}

const SUBSCRIBE = ["sound.subscribe", { tab: "t-1" }];
const unsubscribe = (subscription) => ["sound.unsubscribe", { subscription }];

class Tab {
  connection = new FakeConnection();
  heard = [];

  constructor(more = {}) {
    this.sound = new TabSound({
      connection: this.connection,
      tab: "t-1",
      player: {
        play: (about, bytes) => this.heard.push(bytes.length),
        stop: () => this.heard.push("stop"),
      },
      isOn: true,
      hasPlayed: false,
      onFirst: () => this.heard.push("first"),
      ...more,
    });
  }

  async start(subscription = 3) {
    this.sound.start();
    await this.connection.answer("sound.subscribe", { subscription });
    this.connection.takeSent();
    this.heard.length = 0;
  }

  receive(subscription = 3) {
    this.connection.tell("binary", frame(subscription));
  }
}

test("listens to a tab, and tells of its first sound", async () => {
  const tab = new Tab();
  tab.sound.start();
  assert.deepEqual(tab.connection.takeSent(), [SUBSCRIBE]);
  await tab.connection.answer("sound.subscribe", { subscription: 3 });
  tab.heard.length = 0;
  tab.receive(4); // A picture.
  tab.receive();
  tab.receive();
  assert.deepEqual(tab.heard, [2, "first", 2]);
  tab.sound.stop();
  assert.deepEqual(tab.connection.takeSent(), [unsubscribe(3)]);
  assert.equal(tab.heard.at(-1), "stop");
  assert.equal(tab.connection.listeners, 0);
});

test("only waits for the first sound while it is off", async () => {
  const tab = new Tab({ isOn: false });
  await tab.start();
  tab.receive();
  assert.deepEqual(tab.heard, ["stop", "first"]);
  assert.deepEqual(tab.connection.takeSent(), [unsubscribe(3)]);
  tab.sound.turn(true);
  assert.deepEqual(tab.connection.takeSent(), [SUBSCRIBE]);
  await tab.connection.answer("sound.subscribe", { subscription: 5 });
  tab.receive(5);
  assert.equal(tab.heard.at(-1), 2);
  tab.sound.turn(false);
  assert.deepEqual(tab.connection.takeSent(), [unsubscribe(5)]);
  assert.equal(tab.heard.at(-1), "stop");
});

test("asks for nothing if it is off and has played before", async () => {
  const tab = new Tab({ isOn: false, hasPlayed: true });
  tab.sound.start();
  await tab.connection.change("lost");
  await tab.connection.change("open");
  assert.deepEqual(tab.connection.sent, []);
});

test("ends what it gets when nobody wants it any more", async () => {
  const tab = new Tab({ hasPlayed: true });
  tab.sound.start();
  tab.sound.turn(false);
  tab.sound.turn(true);
  tab.connection.takeSent();
  await tab.connection.answer("sound.subscribe", { subscription: 1 });
  assert.deepEqual(tab.connection.takeSent(), [unsubscribe(1)]);
  await tab.connection.answer("sound.subscribe", { subscription: 2 });
  assert.deepEqual(tab.connection.takeSent(), []);
  tab.heard.length = 0;
  tab.receive(1);
  tab.receive(2);
  assert.deepEqual(tab.heard, [2]);
});

test("listens again after the connection was lost", async () => {
  const tab = new Tab();
  await tab.start();
  await tab.connection.change("lost");
  tab.receive();
  assert.deepEqual(tab.heard, []);
  await tab.connection.change("open");
  assert.deepEqual(tab.connection.takeSent(), [SUBSCRIBE]);
  // The clocks may be others.
  assert.deepEqual(tab.heard, ["stop"]);
  await tab.connection.answer("sound.subscribe", { subscription: 1 });
  tab.receive(1);
  assert.equal(tab.heard[1], 2);
});

test("leaves it to the pictures to say why there is nothing", async () => {
  const tab = new Tab();
  tab.sound.start();
  await tab.connection.refuse("sound.subscribe", "unknown-tab");
  tab.connection.takeSent();
  tab.sound.stop();
  assert.deepEqual(tab.connection.takeSent(), []);
});

test("has nothing to end when the tab is gone", async () => {
  const tab = new Tab();
  await tab.start();
  tab.connection.tell("message", "sound.ended", { subscription: 3 });
  tab.sound.stop();
  assert.deepEqual(tab.connection.takeSent(), []);
});

test("remembers what the person has chosen", () => {
  const kept = new Map();
  const storage = {
    getItem: (name) => kept.get(name) ?? null,
    setItem: (name, value) => kept.set(name, value),
  };
  assert.equal(readSoundChoice(storage), true);
  keepSoundChoice(storage, false);
  assert.equal(readSoundChoice(storage), false);
  keepSoundChoice(storage, true);
  assert.equal(readSoundChoice(storage), true);
  // Some people allow no storage, or it is full.
  assert.equal(readSoundChoice(null), true);
  keepSoundChoice(null, false);
  keepSoundChoice(
    {
      setItem() {
        throw new Error("full");
      },
    },
    false,
  );
});
