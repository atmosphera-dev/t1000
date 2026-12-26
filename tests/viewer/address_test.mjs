// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";

import { readAddress, readableText } from "../../viewer/address.js";
import { readSuffixes } from "../../viewer/suffixes.js";
import { LIST } from "./suffix_list.mjs";

const SUFFIXES = readSuffixes(LIST);

const same = (text) => ({ raw: text, text });
const read = (address) => readAddress(address, SUFFIXES);

test("takes an address apart", () => {
  const address =
    "https://login.example.co.uk:8443/a/b%20c?next=%2Fhome&lang=de#top";
  assert.deepEqual(read(address), {
    full: address,
    scheme: "https",
    user: same(""),
    host: "login.example.co.uk",
    subdomain: "login.",
    domain: "example.co.uk",
    port: "8443",
    isUsualPort: false,
    path: { raw: "/a/b%20c", text: "/a/b c" },
    query: [
      { name: same("next"), value: same("%2Fhome") },
      { name: same("lang"), value: same("de") },
    ],
    fragment: same("top"),
  });
});

test("says what is not there", () => {
  const address = read("http://example.com");
  assert.equal(address.subdomain, "");
  assert.deepEqual([address.port, address.isUsualPort], ["80", true]);
  assert.deepEqual(address.path, same("/"));
  assert.equal(address.query, null);
  assert.equal(address.fragment, null);
  const empty = read("http://example.com/?#");
  assert.deepEqual(empty.query, []);
  assert.deepEqual(empty.fragment, same(""));
});

test("keeps every parameter, in its order and at any length", () => {
  const long = "x".repeat(100000);
  const { query } = read(
    `https://example.com/?a=1&a=2&b&c=&=d&&e=f=g&a+b=c%2Bd&long=${long}#a?b=c`,
  );
  assert.deepEqual(
    query.map(({ name, value }) => [name.text, value && value.text]),
    [
      ["a", "1"],
      ["a", "2"],
      ["b", null],
      ["c", ""],
      ["", "d"],
      ["", null],
      ["e", "f=g"],
      ["a+b", "c%2Bd"],
      ["long", long],
    ],
  );
});

test("keeps escaped delimiters in parameters, and decodes the rest", () => {
  const { query } = read("https://a.com/?to=%2Fcaf%C3%A9%3Fx%3D1%2525&%26=1");
  assert.deepEqual(query[0].value, {
    raw: "%2Fcaf%C3%A9%3Fx%3D1%2525",
    text: "%2Fcaf\u00e9%3Fx%3D1%2525",
  });
  assert.equal(query[1].name.text, "%26");
});

test("tells where a browser goes, not what it looks like", () => {
  const hosts = {
    "https://a.com\\@b.de/": "a.com",
    "https://a.com@b.de/": "b.de",
    " HTTPS://A.\tCOM ": "a.com",
    "http://2130706433/": "127.0.0.1",
    "http://a.com%2Eb.de/": "a.com.b.de",
    "http://\uff41.com/": "a.com",
    "http://\u0430.com/": "xn--80a.com", // A Cyrillic letter.
  };
  for (const [address, host] of Object.entries(hosts)) {
    assert.equal(read(address).host, host, address);
  }
  assert.deepEqual(read("https://a.com:x%40y@b.de/").user, same("a.com:x%40y"));
});

test("reads hosts without a domain", () => {
  for (const host of ["localhost", "127.0.0.1", "[::1]", "co.uk"]) {
    const address = read(`http://${host}:8080/`);
    assert.deepEqual([address.subdomain, address.domain], [host, ""]);
  }
});

test("reads addresses without a host", () => {
  const blank = read("about:blank");
  assert.deepEqual(
    [blank.scheme, blank.host, blank.domain, blank.port, blank.path.text],
    ["about", "", "", "", "blank"],
  );
  const data = read("data:text/html,<b>%3Ci%3E</b>");
  assert.equal(data.path.text, "text/html,<b><i></b>");
});

test("knows what is no address", () => {
  assert.equal(read(""), null);
  assert.equal(read("example.com/a"), null);
  assert.equal(read("http://"), null);
});

test("decodes only what can be read without a doubt", () => {
  const cases = {
    "caf%C3%A9%20%e2%82%ac%F0%9F%98%80": "caf\u00e9 \u20ac\u{1f600}",
    "%2F%25%41": "%2F%25A",
    // Not UTF-8, cut short, or no escape at all.
    "%ff%C3%A9%C3%28%E2%82x%F0%9F": "%ff\u00e9%C3(%E2%82x%F0%9F",
    "100%&%zz": "100%&%zz",
    // Nobody would see these, or they turn the text around.
    "a%00%0A%7F%C2%A0%E2%80%8B%E2%80%AE%E3%85%A4b":
      "a%00%0A%7F%C2%A0%E2%80%8B%E2%80%AE%E3%85%A4b",
  };
  for (const [raw, text] of Object.entries(cases)) {
    assert.equal(readableText(raw, "/%"), text);
  }
});

test("never passes on a hidden character", () => {
  const address = read("https://a.com/\u202e\n\u200b?\u202e=\u2066#\u2028");
  assert.match(JSON.stringify(address), /^[\x20-\x7e]*$/);
  assert.equal(address.path.text, "/%E2%80%AE%E2%80%8B");
});

test("keeps the dot at the end of a host", () => {
  const split = (host) => {
    const { subdomain, domain } = read(`https://${host}/`);
    return [subdomain, domain];
  };
  assert.deepEqual(split("www.a.com."), ["www.", "a.com."]);
  assert.deepEqual(split("a.com."), ["", "a.com."]);
  assert.deepEqual(split("localhost."), ["localhost.", ""]);
});
