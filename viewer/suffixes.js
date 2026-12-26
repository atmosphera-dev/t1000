// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Finds the part of a host name that somebody has registered, with the Public
// Suffix List (https://publicsuffix.org).

const BEGIN = "// ===BEGIN ICANN DOMAINS===";
const END = "// ===END ICANN DOMAINS===";

// As addresses have it: in lower case, and in ASCII.
function asciiName(name) {
  // Most of the list is ASCII already, and parsing an address takes time.
  return /^[\x20-\x7e]*$/.test(name)
    ? name.toLowerCase()
    : new URL(`http://${name}`).hostname;
}

// The rules of registries, without those of private companies, from the text of
// the list. Throws if the text is something else.
export function readSuffixes(text) {
  const begin = text.indexOf(BEGIN);
  const end = text.indexOf(END);
  if (begin < 0 || end < begin) {
    throw new Error("This is not the Public Suffix List.");
  }
  const suffixes = {
    exact: new Set(), // "co.uk"
    below: new Set(), // "ck" for "*.ck"
    exceptions: new Set(), // "www.ck" for "!www.ck"
  };
  for (const line of text.slice(begin, end).split("\n")) {
    const rule = line.trim();
    if (rule === "" || rule.startsWith("//")) {
      continue;
    }
    if (rule.startsWith("!")) {
      suffixes.exceptions.add(asciiName(rule.slice(1)));
    } else if (rule.startsWith("*.")) {
      suffixes.below.add(asciiName(rule.slice(2)));
    } else {
      suffixes.exact.add(asciiName(rule));
    }
  }
  return suffixes;
}

// Whether |host|, as addresses have it, is a number and not a name.
function isIpAddress(host) {
  return host.startsWith("[") || /^\d+(\.\d+){3}$/.test(host);
}

// "example.co.uk" for "www.example.co.uk", or "" if nobody has registered
// anything there: an IP address, "localhost", or "co.uk" itself. |host| is as
// addresses have it.
export function registrableDomain(host, suffixes) {
  if (isIpAddress(host)) {
    return "";
  }
  const labels = host.replace(/\.$/, "").split(".");
  const from = (i) => labels.slice(i).join(".");
  const all = labels.map((_, i) => i);
  // An exception is itself registrable. Otherwise the longest rule counts, and
  // without one the last label is the suffix.
  const exception = all.find((i) => suffixes.exceptions.has(from(i)));
  if (exception !== undefined) {
    return from(exception);
  }
  const suffix =
    all.find(
      (i) =>
        suffixes.exact.has(from(i)) ||
        (i + 1 < labels.length && suffixes.below.has(from(i + 1))),
    ) ?? labels.length - 1;
  return suffix === 0 ? "" : from(suffix - 1);
}
