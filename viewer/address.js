// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Takes an address apart, so that a person can see where they are before they type
// a password. Nothing is shortened or left out. Everything here is plain text: put
// it on a page with textContent, never as HTML.

import { registrableDomain } from "./suffixes.js";

const USUAL_PORTS = {
  "http:": "80",
  "https:": "443",
  "ws:": "80",
  "wss:": "443",
  "ftp:": "21",
};

// Characters that nobody sees, or that change the order of others: they could
// make an address look like another one. A plain space is none of them.
const HIDDEN = /(?! )[\p{C}\p{Z}\p{Default_Ignorable_Code_Point}]/u;

// |raw|, which is ASCII, for people. Escapes stay if they are not UTF-8, or stand
// for a character that nobody sees, or for one in |kept|, whose meaning would be
// lost.
export function readableText(raw, kept) {
  return raw.replace(/(?:%[0-9a-f]{2})+/gi, (escapes) => {
    let text = "";
    for (let i = 0; i < escapes.length; ) {
      const first = parseInt(escapes.slice(i + 1, i + 3), 16);
      const bytes = first < 0xc0 ? 1 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
      const escape = escapes.slice(i, i + 3 * bytes);
      let character = null;
      try {
        character = decodeURIComponent(escape);
      } catch {
        // Not UTF-8. The next byte may be the start of something.
      }
      if (character === null) {
        text += escapes.slice(i, i + 3);
        i += 3;
      } else {
        const stays = kept.includes(character) || HIDDEN.test(character);
        text += stays ? escape : character;
        i += escape.length;
      }
    }
    return text;
  });
}

const DELIMITERS = ":/?#[]@!$&'()*+,;=%";

function part(raw, kept = DELIMITERS) {
  return { raw, text: readableText(raw, kept) };
}

function readParameter(piece) {
  const equals = piece.indexOf("=");
  const name = equals < 0 ? piece : piece.slice(0, equals);
  return {
    name: part(name, "%+&="),
    value: equals < 0 ? null : part(piece.slice(equals + 1)),
  };
}

function readQuery(raw) {
  return raw.split("&").map(readParameter);
}

// What stands before the domain, with its dot, or the whole host if there is no
// domain. A dot at the very end belongs to the domain: it is another host with it.
function splitHost(host, suffixes) {
  const domain = host === "" ? "" : registrableDomain(host, suffixes);
  if (domain === "") {
    return { subdomain: host, domain };
  }
  const start = host.replace(/\.$/, "").length - domain.length;
  return { subdomain: host.slice(0, start), domain: host.slice(start) };
}

// The parts of |address| the way browsers understand it, which can differ from the
// way it looks: "https://a.example\@b.example/" leads to a.example. Null if it is
// no address. |suffixes| are from readSuffixes(). Parts have a |text| for people and
// a |raw| one as it is sent; what is not there is "" or null.
export function readAddress(address, suffixes) {
  let url;
  try {
    url = new URL(address);
  } catch {
    return null;
  }
  const full = url.href;
  const [beforeFragment] = full.split("#", 1);
  const question = beforeFragment.indexOf("?");
  const host = url.hostname;
  const query = question < 0 ? null : beforeFragment.slice(question + 1);
  return {
    full,
    scheme: url.protocol.slice(0, -1),
    // A name, and maybe a password, that some use to fake a host.
    user: part(url.username + (url.password && `:${url.password}`)),
    host,
    ...splitHost(host, suffixes),
    port: url.port || (USUAL_PORTS[url.protocol] ?? ""),
    isUsualPort: url.port === "",
    path: part(url.pathname),
    // "?" alone has no parameters, and "?&" has two that are empty.
    query: query === "" ? [] : query && readQuery(query),
    fragment:
      full.length === beforeFragment.length
        ? null
        : part(full.slice(beforeFragment.length + 1)),
  };
}
