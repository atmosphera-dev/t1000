// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_FIELDS_H_
#define T1000_DEVTOOLS_FIELDS_H_

#include <cstdint>
#include <initializer_list>
#include <string>

#include "commands/json.h"

namespace t1000 {

// Reads what developer tools say. A page has a say in much of that, so nothing
// here can fail, and nobody in this directory reads a message in another way:
// Json::value(), at() and get() throw if something has another type than usual.
//
// What is missing, or is something else, counts as empty.

// What is at |path| in |json|, by names, or else null. Lives as long as |json|.
const Json& Inside(const Json& json, std::initializer_list<const char*> path);

std::string AsText(const Json& json);
bool AsFlag(const Json& json);
double AsNumber(const Json& json);
// Whole ones. 0 also if it does not fit.
int AsInt(const Json& json);
uint64_t AsCount(const Json& json);  // At most 2^53, 0 for less than that.
// |json| itself or an empty one.
const Json& AsObject(const Json& json);
const Json& AsList(const Json& json);

// The same of what is called |name| in |object|.
inline std::string TextOf(const Json& object, const char* name) {
  return AsText(Inside(object, {name}));
}
inline bool FlagOf(const Json& object, const char* name) {
  return AsFlag(Inside(object, {name}));
}
inline double NumberOf(const Json& object, const char* name) {
  return AsNumber(Inside(object, {name}));
}
inline int IntOf(const Json& object, const char* name) {
  return AsInt(Inside(object, {name}));
}
inline uint64_t CountOf(const Json& object, const char* name) {
  return AsCount(Inside(object, {name}));
}
inline const Json& ObjectOf(const Json& object, const char* name) {
  return AsObject(Inside(object, {name}));
}
inline const Json& ListOf(const Json& object, const char* name) {
  return AsList(Inside(object, {name}));
}

}  // namespace t1000

#endif  // T1000_DEVTOOLS_FIELDS_H_
