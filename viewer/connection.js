// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A connection to T1000's public API, for a page that a person looks at. See
// docs/PUBLIC-API.md.

const FIRST_RETRY_MS = 500;
const LAST_RETRY_MS = 10000;

// What T1000 answers instead of a result. The codes "not-connected" and
// "connection-lost" are from here.
export class T1000Error extends Error {
  constructor(code, message, details = null) {
    super(message);
    this.name = "T1000Error";
    this.code = code;
    this.details = details;
  }
}

const STORED_TOKEN = "t1000.token";

// The browser's sessionStorage, or null if the person allows no storage.
export function tabStorage() {
  try {
    return sessionStorage;
  } catch {
    return null;
  }
}

// The token of an address like "http://localhost:4000/#token=0f3a", or "". It is
// taken out of the address bar, so that nobody copies it with the address and the
// browser's history does not keep it. |storage| does: with tabStorage(), a page that
// is loaded again finds it there, and closing the tab forgets it. If it cannot be
// stored, it stays in the address, or loading the page again would lose it.
export function takeToken(location, history, storage) {
  const parts = location.hash.replace(/^#/, "").split("&");
  const isToken = (part) => part.startsWith("token=");
  const found = parts.find(isToken);
  if (found === undefined) {
    return storage?.getItem(STORED_TOKEN) ?? "";
  }
  const token = decode(found.slice("token=".length));
  try {
    storage.setItem(STORED_TOKEN, token);
  } catch {
    return token;
  }
  const rest = parts.filter((part) => !isToken(part)).join("&");
  history.replaceState(
    history.state,
    "",
    location.pathname + location.search + (rest && `#${rest}`),
  );
  return token;
}

function decode(text) {
  try {
    return decodeURIComponent(text);
  } catch {
    return text; // It has a "%" that nobody has encoded.
  }
}

// Where T1000 has its WebSocket if |page| is the address of the viewer.
export function socketAddress(page) {
  const url = new URL("api", page);
  url.protocol = url.protocol === "https:" ? "wss:" : "ws:";
  url.hash = "";
  return url.href;
}

// How long to wait before the next try, after |failures| in a row.
export function retryDelay(failures) {
  return Math.min(FIRST_RETRY_MS * 2 ** (failures - 1), LAST_RETRY_MS);
}

function errorFrom(answer) {
  const { code, details } = answer.data ?? {};
  return new T1000Error(code ?? String(answer.code), answer.message, details);
}

// Connects again by itself until close(), or until T1000 refuses it. |state| is
// one of:
//   "closed"      before open() and after close()
//   "connecting"  for the first time
//   "open"
//   "lost"        and trying again. What the connection had is gone: its
//                 subscriptions, the help it had taken, the keys it held
//   "refused"     for good; |problem| says why, for example a wrong token
//
// Listeners are objects with any of these methods:
//   changed(state)
//   event(name, data)        after a call of "events.subscribe"
//   message(method, params)  about live pictures and input
//   binary(buffer)           a live picture
export class Connection {
  state = "closed";
  problem = null;
  // The name of this connection in what T1000 tells about it.
  caller = null;

  #url;
  #token;
  #name;
  #makeSocket;
  #listeners = new Set();
  #socket = null;
  #calls = new Map(); // By ID, those without an answer.
  #lastId = 0;
  #failures = 0;
  #timer = null;

  constructor({ url, token, name, makeSocket = (to) => new WebSocket(to) }) {
    this.#url = url;
    this.#token = token;
    this.#name = name;
    this.#makeSocket = makeSocket;
  }

  // Returns a function that ends it.
  listen(listener) {
    this.#listeners.add(listener);
    return () => this.#listeners.delete(listener);
  }

  open() {
    if (this.#socket || this.#timer !== null) {
      return;
    }
    this.problem = null;
    this.#connect();
    this.#change("connecting");
  }

  close() {
    clearTimeout(this.#timer);
    this.#timer = null;
    this.#drop();
    this.#change("closed");
  }

  // Promises the result. Fails with a T1000Error.
  call(method, params = {}) {
    if (this.state !== "open") {
      return Promise.reject(
        new T1000Error("not-connected", "There is no connection to T1000."),
      );
    }
    return this.#request(method, params);
  }

  // For what needs no answer. Returns whether there is a connection.
  notify(method, params = {}) {
    if (this.state !== "open") {
      return false;
    }
    this.#send({ jsonrpc: "2.0", method, params });
    return true;
  }

  #connect() {
    const socket = this.#makeSocket(this.#url);
    this.#socket = socket;
    socket.binaryType = "arraybuffer";
    const whileCurrent = (handle) => (event) => {
      if (socket === this.#socket) {
        handle(event);
      }
    };
    socket.onopen = whileCurrent(() => this.#sayHello(socket));
    socket.onmessage = whileCurrent((event) => this.#receive(event.data));
    socket.onclose = whileCurrent(() => this.#lose());
  }

  async #sayHello(socket) {
    try {
      const { caller } = await this.#request("hello", {
        versions: [0],
        name: this.#name,
        kind: "person",
        token: this.#token,
      });
      if (socket === this.#socket) {
        this.caller = caller;
        this.#failures = 0;
        this.#change("open");
      }
    } catch (error) {
      if (socket !== this.#socket) {
        return;
      }
      if (error.code === "shutting-down") {
        return this.#lose(); // Another T1000 may start.
      }
      this.#drop();
      this.problem = error;
      this.#change("refused");
    }
  }

  #lose() {
    this.#drop();
    ++this.#failures;
    this.#timer = setTimeout(() => {
      this.#timer = null;
      this.#connect();
    }, retryDelay(this.#failures));
    this.#change("lost");
  }

  // Forgets the socket and everything that belongs to it.
  #drop() {
    const socket = this.#socket;
    this.#socket = null;
    this.caller = null;
    socket?.close();
    const calls = [...this.#calls.values()];
    this.#calls.clear();
    for (const { reject } of calls) {
      reject(
        new T1000Error("connection-lost", "The connection to T1000 is lost."),
      );
    }
  }

  #request(method, params) {
    const id = ++this.#lastId;
    return new Promise((resolve, reject) => {
      this.#calls.set(id, { resolve, reject });
      this.#send({ jsonrpc: "2.0", id, method, params });
    });
  }

  #send(message) {
    this.#socket.send(JSON.stringify(message));
  }

  #receive(data) {
    if (typeof data !== "string") {
      return this.#tell("binary", data);
    }
    const message = JSON.parse(data);
    if (message.method === "event") {
      this.#tell("event", message.params.name, message.params.data);
    } else if (message.method !== undefined) {
      this.#tell("message", message.method, message.params);
    } else {
      this.#answer(message);
    }
  }

  #answer(message) {
    const call = this.#calls.get(message.id);
    this.#calls.delete(message.id);
    if (message.error) {
      call?.reject(errorFrom(message.error));
    } else {
      call?.resolve(message.result);
    }
  }

  #change(state) {
    if (state !== this.state) {
      this.state = state;
      this.#tell("changed", state);
    }
  }

  #tell(what, ...details) {
    for (const listener of [...this.#listeners]) {
      // One before it may have ended it.
      if (this.#listeners.has(listener)) {
        listener[what]?.(...details);
      }
    }
  }
}
