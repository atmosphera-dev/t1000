// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The live pictures of one tab, decoded and ready to be drawn.

// The two parts of a binary message: what T1000 says about the picture, and the
// file.
export function readFrame(buffer) {
  const length = new DataView(buffer).getUint32(0);
  const text = new TextDecoder().decode(new Uint8Array(buffer, 4, length));
  return { about: JSON.parse(text), bytes: new Uint8Array(buffer, 4 + length) };
}

function decodeImage(bytes, format) {
  return createImageBitmap(new Blob([bytes], { type: `image/${format}` }));
}

// After these, everything starts again with the next connection.
const COME_BACK = ["connection-lost", "shutting-down"];

const SIZES = ["width", "height", "pageWidth", "pageHeight"];

function describePicture(about, image) {
  return {
    image,
    subscription: about.subscription,
    picture: about.picture,
    document: about.document,
    width: about.width,
    height: about.height,
    pageWidth: about.page_width,
    pageHeight: about.page_height,
  };
}

// Watches |tab| over |connection| from start() to stop(), also after the
// connection was lost and is back. The callbacks:
//   onSize({width, height, pageWidth, pageHeight})  right before the first
//       picture and before each one with another size. The first two are pixels of
//       the picture, the others CSS pixels of the page
//   onPicture(picture)  the newest there is; those that came while another one
//       was decoded are left out. |picture.image| can be drawn until the next
//       call or stop(), and is closed then
//   onEnd(error)  nothing more comes: the tab is gone (null), or T1000 refuses
//   onProblem(error)  a picture could not be shown. The next ones still come
export class TabPictures {
  #connection;
  #wishes;
  #on;
  #decode;
  #stopListening = null;
  // The subscription of now, or null. A new object each time, so that what was
  // begun for an earlier one can tell.
  #run = null;
  #shown = null;
  #shownIn = null; // The subscription it came in.

  constructor({
    connection,
    tab,
    maxWidth,
    maxHeight,
    onPicture,
    onSize = () => {},
    onEnd = () => {},
    onProblem = () => {},
    decode = decodeImage,
  }) {
    this.#connection = connection;
    this.#wishes = {
      tab,
      formats: ["jpeg"],
      max_width: maxWidth,
      max_height: maxHeight,
    };
    this.#on = { picture: onPicture, size: onSize, end: onEnd };
    this.#on.problem = onProblem;
    this.#decode = decode;
  }

  // For another size of what shows the pictures. Without a number: no limit.
  setLimits({ maxWidth, maxHeight }) {
    const { max_width, max_height } = this.#wishes;
    if (max_width === maxWidth && max_height === maxHeight) {
      return; // Each change costs a picture.
    }
    this.#wishes = {
      ...this.#wishes,
      max_width: maxWidth,
      max_height: maxHeight,
    };
    this.#sendLimits();
  }

  // Unless the subscription is still on its way, which then does it.
  #sendLimits() {
    const subscription = this.#run?.subscription;
    if (subscription) {
      const { max_width, max_height } = this.#wishes;
      this.#connection.notify("pictures.change", {
        subscription,
        max_width,
        max_height,
      });
    }
  }

  // The picture on the screen, or null if input cannot refer to one now.
  get current() {
    return this.#run && this.#run === this.#shownIn ? this.#shown : null;
  }

  start() {
    if (this.#stopListening) {
      return;
    }
    this.#stopListening = this.#connection.listen({
      changed: (state) => this.#onConnection(state),
      binary: (buffer) => this.#onFrame(readFrame(buffer)),
      message: (method, params) => this.#onMessage(method, params),
    });
    this.#onConnection(this.#connection.state);
  }

  stop() {
    const subscription = this.#run?.subscription;
    if (subscription) {
      this.#connection.notify("pictures.unsubscribe", { subscription });
    }
    this.#finish();
  }

  #onConnection(state) {
    if (state === "open") {
      this.#subscribe();
    } else {
      this.#run = null;
    }
  }

  async #subscribe() {
    const run = {
      subscription: null,
      decoding: false,
      waiting: null, // The newest that came meanwhile.
      skipped: 0, // Those before it, which T1000 may replace now.
    };
    this.#run = run;
    const wishes = this.#wishes;
    let subscription;
    try {
      ({ subscription } = await this.#connection.call(
        "pictures.subscribe",
        wishes,
      ));
    } catch (error) {
      if (run === this.#run && !COME_BACK.includes(error.code)) {
        this.#finish();
        this.#on.end(error);
      }
      return;
    }
    if (run !== this.#run) {
      // Stopped meanwhile.
      this.#connection.notify("pictures.unsubscribe", { subscription });
      return;
    }
    run.subscription = subscription;
    if (wishes !== this.#wishes) {
      this.#sendLimits();
    }
    // So that one is on its way while another is decoded.
    this.#askFor(1);
  }

  #askFor(count) {
    const { subscription } = this.#run;
    for (let i = 0; i < count; ++i) {
      this.#connection.notify("pictures.next", { subscription });
    }
  }

  #onFrame({ about, bytes }) {
    const run = this.#run;
    if (!run || about.subscription !== run.subscription) {
      return;
    }
    if (run.decoding) {
      run.skipped += run.waiting ? 1 : 0;
      run.waiting = { about, bytes };
    } else {
      this.#show(run, about, bytes);
    }
  }

  async #show(run, about, bytes) {
    run.decoding = true;
    this.#askFor(1);
    try {
      const image = await this.#decode(bytes, about.format);
      if (run === this.#run) {
        this.#give(run, describePicture(about, image));
      } else {
        image.close();
      }
    } catch (error) {
      if (run === this.#run) {
        this.#on.problem(error);
      }
    } finally {
      // Whatever happens with this one, the next ones still come.
      run.decoding = false;
    }
    if (run === this.#run && run.waiting) {
      const { waiting, skipped } = run;
      run.waiting = null;
      run.skipped = 0;
      this.#askFor(skipped);
      this.#show(run, waiting.about, waiting.bytes);
    }
  }

  #give(run, picture) {
    const before = this.#shown;
    this.#shown = picture;
    this.#shownIn = run;
    try {
      if (SIZES.some((name) => before?.[name] !== picture[name])) {
        this.#on.size(
          Object.fromEntries(SIZES.map((name) => [name, picture[name]])),
        );
      }
      if (picture === this.#shown) {
        this.#on.picture(picture);
      } // Or it was stopped just now.
    } finally {
      before?.image.close();
    }
  }

  #onMessage(method, params) {
    if (
      method === "pictures.ended" &&
      this.#run?.subscription === params.subscription
    ) {
      this.#finish();
      this.#on.end(null);
    }
  }

  #finish() {
    this.#run = null;
    this.#stopListening?.();
    this.#stopListening = null;
    this.#shown?.image.close();
    this.#shown = null;
    this.#shownIn = null;
  }
}
