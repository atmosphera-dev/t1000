// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
import { T1000Error } from "../../viewer/connection.js";

// Stands in for Connection. Tests say what comes and look at what was sent.
export class FakeConnection {
  state = "open";
  problem = null;
  caller = "viewer #1";
  sent = []; // [method, params] of everything.
  #listeners = new Set();
  #calls = [];

  listen(listener) {
    this.#listeners.add(listener);
    return () => this.#listeners.delete(listener);
  }

  get listeners() {
    return this.#listeners.size;
  }

  notify(method, params) {
    if (this.state !== "open") {
      return false;
    }
    this.sent.push([method, params]);
    return true;
  }

  call(method, params) {
    this.sent.push([method, params]);
    return new Promise((resolve, reject) => {
      this.#calls.push({ method, resolve, reject });
    });
  }

  // Answers the oldest open call of |method|.
  async answer(method, result = {}) {
    this.#take(method).resolve(result);
    await settle();
  }

  async refuse(method, code) {
    this.#take(method).reject(new T1000Error(code, `It is ${code}.`));
    await settle();
  }

  async change(state) {
    this.state = state;
    if (state !== "open") {
      for (const { reject } of this.#calls.splice(0)) {
        reject(new T1000Error("connection-lost", "It is lost."));
      }
    }
    this.tell("changed", state);
    await settle();
  }

  tell(what, ...details) {
    for (const listener of [...this.#listeners]) {
      if (this.#listeners.has(listener)) {
        listener[what]?.(...details);
      }
    }
  }

  // What was sent since the last look.
  takeSent() {
    return this.sent.splice(0);
  }

  #take(method) {
    const i = this.#calls.findIndex((call) => call.method === method);
    if (i < 0) {
      throw new Error(`there is no open call of ${method}`);
    }
    return this.#calls.splice(i, 1)[0];
  }
}

// Lets everything run that waits for a promise which is settled.
export function settle() {
  return new Promise((resolve) => setImmediate(resolve));
}
