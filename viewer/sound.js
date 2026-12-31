// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The live sound of one tab, and what plays it.

import { readFrame } from "./pictures.js";

// All in seconds. So long a piece waits before it is heard, because the next ones may
// take longer to get here.
const IN_HAND = 0.07;
// If even the quickest of them has more or less left than this, the network or one of the
// clocks has changed, and the wait begins anew.
const MOST_IN_HAND = 0.14;
const LEAST_IN_HAND = 0.03;
const A_WHILE = 0.5;
// In a longer silence than this, the clocks may drift apart by more than one can hear.
const LONG_PAUSE = 60;
// It gets loud and silent this slowly around a gap, which would click otherwise.
const FADE = 0.004;
// What the browser has computed ahead cannot be changed any more.
const COMPUTED_AHEAD = 0.02;
// The times of pieces are rounded, and may be off by a little more. What is longer than
// this is silence.
const ROUNDING = 0.005;

// The samples of a piece as Web Audio wants them, a list for each channel.
export function readSamples({ channels, frames }, bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const lists = Array.from(
    { length: channels },
    () => new Float32Array(frames),
  );
  // Plain loops, because this runs for every sample.
  let at = 0;
  for (let frame = 0; frame < frames; ++frame) {
    for (let channel = 0; channel < channels; ++channel, at += 2) {
      lists[channel][frame] = view.getInt16(at, true) / 32767;
    }
  }
  return lists;
}

// Says when to play what. A piece that comes too late is left out: playing it would put
// all that follows further behind the picture.
export class Schedule {
  #rate;
  #shift = null; // From the session's clock to that of the player.
  #end = -Infinity; // Of the last piece that is played, in samples.
  #lastTime = -Infinity; // On the session's clock.
  #since = null; // Since then |#quickest| is measured.
  #quickest = -Infinity; // The most that a piece had left.

  constructor(rate) {
    this.#rate = rate;
  }

  // For a piece of |frames| samples that comes |now| and was played at |time| in the
  // session. Returns {at, follows}, or null for one that is too late. |follows| says
  // that it begins where the one before it ends.
  place(now, time, frames) {
    if (this.#shift === null || time - this.#lastTime > LONG_PAUSE) {
      this.#aim(now, time); // Nothing is heard now, so nobody notices.
    }
    this.#lastTime = time;
    this.#measure(now, time);
    const wanted = Math.ceil((time + this.#shift) * this.#rate);
    const distance = wanted - this.#end;
    // One that comes a little too early only moves, or all of it would be missing.
    const follows = distance > -frames / 2 && distance < ROUNDING * this.#rate;
    const start = follows ? this.#end : wanted;
    if ((distance < 0 && !follows) || start / this.#rate < now) {
      return null;
    }
    this.#end = start + frames;
    return { at: start / this.#rate, follows };
  }

  #aim(now, time) {
    this.#shift = now + IN_HAND - time;
    this.#since = null;
  }

  #measure(now, time) {
    const left = time + this.#shift - now;
    if (left > MOST_IN_HAND) {
      this.#aim(now, time);
      return;
    }
    if (this.#since === null) {
      this.#since = now;
      this.#quickest = left;
      return;
    }
    this.#quickest = Math.max(this.#quickest, left);
    if (now - this.#since >= A_WHILE) {
      if (this.#quickest < LEAST_IN_HAND) {
        this.#shift += IN_HAND - this.#quickest;
      }
      this.#since = null;
    }
  }
}

// Plays pieces through Web Audio. An AudioWorklet would be the usual way, but browsers
// have none for a page that comes over plain http from another machine.
export class SoundPlayer {
  #makeContext;
  #context = null; // Only while there is something to play.
  #gain = null;
  #schedule = null;
  #fadesAt = 0; // From then on it gets silent, unless more comes before.
  #isAllowed = false;
  #refusedRate = null; // Of what came before it was allowed.

  constructor(makeContext = (sampleRate) => new AudioContext({ sampleRate })) {
    this.#makeContext = makeContext;
  }

  // For every click and key. Browsers let a page play nothing before the first one, and
  // some only what begins during one.
  allow() {
    this.#isAllowed = true;
    if (this.#refusedRate !== null) {
      this.#open(this.#refusedRate);
    } else if (this.#context && this.#context.state !== "running") {
      this.#context.resume();
      this.#startOver(); // What was to be played before is old.
    }
  }

  // A piece as T1000 describes it, and its bytes.
  play(about, bytes) {
    const { rate, frames } = about;
    if (!this.#isAllowed) {
      this.#refusedRate = rate;
      return;
    }
    if (this.#context?.sampleRate !== rate) {
      this.#open(rate);
    }
    const now = this.#context.currentTime;
    const place = this.#schedule.place(now, about.time_us / 1e6, frames);
    if (!place) {
      return;
    }
    const goesOn = place.follows && now + COMPUTED_AHEAD < this.#fadesAt;
    this.#fade(place.at, place.at + frames / rate, goesOn);
    const source = this.#context.createBufferSource();
    source.buffer = this.#bufferOf(about, bytes);
    source.connect(this.#gain);
    source.start(place.at);
  }

  // At once.
  stop() {
    this.#gain?.disconnect();
    this.#context?.close();
    this.#context = null;
    this.#gain = null;
    this.#schedule = null;
    this.#refusedRate = null;
  }

  #open(rate) {
    this.stop();
    this.#context = this.#makeContext(rate);
    this.#startOver();
  }

  #startOver() {
    this.#gain?.disconnect();
    this.#gain = this.#context.createGain();
    this.#gain.connect(this.#context.destination);
    this.#schedule = new Schedule(this.#context.sampleRate);
    this.#fadesAt = 0;
  }

  // Nobody knows whether another piece will come in time. So each one ends silent, until
  // the next one is there and takes that back.
  #fade(start, end, goesOn) {
    const { gain } = this.#gain;
    if (goesOn) {
      gain.cancelScheduledValues(this.#fadesAt);
    } else {
      gain.setValueAtTime(0, start);
      gain.linearRampToValueAtTime(1, start + FADE);
    }
    this.#fadesAt = end - FADE;
    gain.setValueAtTime(1, this.#fadesAt);
    gain.linearRampToValueAtTime(0, end);
  }

  #bufferOf(about, bytes) {
    const buffer = this.#context.createBuffer(
      about.channels,
      about.frames,
      about.rate,
    );
    readSamples(about, bytes).forEach((samples, channel) =>
      buffer.copyToChannel(samples, channel),
    );
    return buffer;
  }
}

// Listens to |tab| over |connection| from start() to stop(), also after the connection
// was lost and is back. While it is off, it only waits for the first sound, if there was
// none yet: then |onFirst| is called, and the person can be asked. |player| has play()
// and stop().
export class TabSound {
  #connection;
  #tab;
  #player;
  #onFirst;
  #isOn;
  #hasPlayed;
  #stopListening = null;
  // The subscription of now, or null. A new object each time, as in TabPictures.
  #run = null;

  constructor({ connection, tab, player, isOn, hasPlayed, onFirst }) {
    this.#connection = connection;
    this.#tab = tab;
    this.#player = player;
    this.#isOn = isOn;
    this.#hasPlayed = hasPlayed;
    this.#onFirst = onFirst;
  }

  start() {
    this.#stopListening = this.#connection.listen({
      changed: () => this.#onConnection(),
      binary: (buffer) => this.#onFrame(readFrame(buffer)),
      message: (method, params) => this.#onMessage(method, params),
    });
    this.#update();
  }

  stop() {
    this.#stopListening?.();
    this.#stopListening = null;
    this.#leave();
  }

  turn(on) {
    this.#isOn = on;
    this.#update();
  }

  #onConnection() {
    this.#run = null;
    this.#update();
  }

  #update() {
    const wants = this.#isOn || !this.#hasPlayed;
    if (!wants) {
      this.#leave();
    } else if (!this.#run && this.#connection.state === "open") {
      this.#subscribe();
    }
  }

  #leave() {
    const subscription = this.#run?.subscription;
    if (subscription) {
      this.#connection.notify("sound.unsubscribe", { subscription });
    }
    this.#run = null;
    this.#player.stop();
  }

  async #subscribe() {
    const run = { subscription: null };
    this.#run = run;
    this.#player.stop(); // It may be another T1000, with other clocks.
    let subscription;
    try {
      ({ subscription } = await this.#connection.call("sound.subscribe", {
        tab: this.#tab,
      }));
    } catch {
      return; // The pictures are refused for the same reason, and say so.
    }
    if (run === this.#run) {
      run.subscription = subscription;
    } else {
      this.#connection.notify("sound.unsubscribe", { subscription });
    }
  }

  #onFrame({ about, bytes }) {
    if (!this.#run || about.subscription !== this.#run.subscription) {
      return;
    }
    if (this.#isOn) {
      this.#player.play(about, bytes);
    }
    if (!this.#hasPlayed) {
      this.#hasPlayed = true;
      this.#update();
      this.#onFirst();
    }
  }

  #onMessage(method, { subscription }) {
    if (method === "sound.ended" && this.#run?.subscription === subscription) {
      this.#run.subscription = null; // There is nothing to end any more.
    }
  }
}

const STORED_CHOICE = "t1000.sound";

// The browser's localStorage, or null if the person allows no storage.
export function lastingStorage() {
  try {
    return localStorage;
  } catch {
    return null;
  }
}

// Whether the person wants to hear tabs, which they do until they say otherwise.
export function readSoundChoice(storage) {
  return storage?.getItem(STORED_CHOICE) !== "off";
}

export function keepSoundChoice(storage, isOn) {
  try {
    storage?.setItem(STORED_CHOICE, isOn ? "on" : "off");
  } catch {
    // It holds until the page is loaded again.
  }
}
