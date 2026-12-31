// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/last_expression.h"

#include <algorithm>
#include <iterator>
#include <string_view>

namespace t1000 {
namespace {

// Each costs a question to the browser. A statement of more lines than that is
// told to return something itself.
constexpr size_t kMostPlaces = 40;
constexpr int kDeepestTemplate = 50;

struct Token {
  size_t start = 0;
  size_t end = 0;
  bool on_new_line = false;
  int depth = 0;  // How many brackets are open around it.
};

template <size_t kCount>
bool IsAmong(std::string_view word, const std::string_view (&words)[kCount]) {
  return std::find(std::begin(words), std::end(words), word) != std::end(words);
}

bool IsOfWord(char byte) {
  return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
         (byte >= '0' && byte <= '9') || byte == '_' || byte == '$' ||
         byte == '#' || static_cast<unsigned char>(byte) >= 0x80;
}

// Splits a script into words, strings, regular expressions and signs, each
// sign for itself. A template with everything in it is one.
class Splitter {
 public:
  explicit Splitter(std::string_view script) : script_(script) {}

  // Empty if it cannot be split.
  std::vector<Token> Split() {
    std::vector<Token> tokens;
    size_t place = 0;
    if (!Read(place, 0, &tokens) || place < script_.size()) {
      tokens.clear();
    }
    return tokens;
  }

 private:
  // Up to the end, or the "}" that nothing in here has opened.
  bool Read(size_t& place, int templates, std::vector<Token>* tokens) {
    std::string_view last;
    bool is_counting = false;  // It ends with "++" or "--".
    int depth = 0;
    for (;;) {
      Token token;
      token.on_new_line = SkipSpace(place);
      if (place >= script_.size()) {
        return depth == 0;
      }
      const char first = script_[place];
      if (first == ')' || first == ']' || first == '}') {
        if (depth == 0) {
          return first == '}';
        }
        --depth;
      }
      token.start = place;
      token.depth = depth;
      if (!SkipToken(place, templates, last, is_counting)) {
        return false;
      }
      token.end = place;
      const std::string_view text =
          script_.substr(token.start, token.end - token.start);
      is_counting = (text == "+" || text == "-") && text == last &&
                    last.data() + 1 == text.data();
      last = text;
      depth += last == "(" || last == "[" || last == "{";
      if (tokens) {
        tokens->push_back(token);
      }
    }
  }

  // Comments too. True if there is a new line in it.
  bool SkipSpace(size_t& place) const {
    bool has_line = false;
    while (place < script_.size()) {
      const std::string_view rest = script_.substr(place);
      if (rest.starts_with("//")) {
        place = std::min(script_.find('\n', place), script_.size());
      } else if (rest.starts_with("/*")) {
        const size_t end = script_.find("*/", place + 2);
        const size_t after =
            end == std::string_view::npos ? script_.size() : end + 2;
        has_line |= script_.substr(place, after - place).find('\n') !=
                    std::string_view::npos;
        place = after;
      } else if (static_cast<unsigned char>(rest[0]) <= ' ') {
        has_line |= rest[0] == '\n';
        ++place;
      } else {
        break;
      }
    }
    return has_line;
  }

  bool SkipToken(size_t& place,
                 int templates,
                 std::string_view last,
                 bool is_counting) {
    const char first = script_[place];
    if (first == '"' || first == '\'') {
      return SkipQuoted(place, first);
    }
    if (first == '`') {
      return SkipTemplate(place, templates);
    }
    if (first == '/' && !is_counting && BeginsExpression(last)) {
      return SkipRegularExpression(place);
    }
    if (!IsOfWord(first)) {
      ++place;
      return true;
    }
    while (place < script_.size() && IsOfWord(script_[place])) {
      ++place;
    }
    return true;
  }

  // Whether a "/" after |last| begins a regular expression and divides nothing.
  static bool BeginsExpression(std::string_view last) {
    constexpr std::string_view kBefore[] = {
        "return", "typeof", "case", "in", "of",    "delete",     "void",
        "throw",  "new",    "else", "do", "await", "instanceof", "yield"};
    if (last.empty() || IsAmong(last, kBefore)) {
      return true;
    }
    const char end = last.back();
    return !IsOfWord(end) && end != ')' && end != ']' && end != '"' &&
           end != '\'' && end != '`' && end != '/';
  }

  bool SkipQuoted(size_t& place, char quote) const {
    for (++place; place < script_.size(); ++place) {
      if (script_[place] == '\\') {
        ++place;
      } else if (script_[place] == quote) {
        ++place;
        return true;
      }
    }
    return false;
  }

  bool SkipRegularExpression(size_t& place) const {
    bool in_class = false;
    for (++place; place < script_.size() && script_[place] != '\n'; ++place) {
      const char byte = script_[place];
      if (byte == '\\') {
        ++place;
      } else if (byte == '[') {
        in_class = true;
      } else if (byte == ']') {
        in_class = false;
      } else if (byte == '/' && !in_class) {
        for (++place; place < script_.size() && IsOfWord(script_[place]);) {
          ++place;  // Its flags.
        }
        return true;
      }
    }
    return false;
  }

  bool SkipTemplate(size_t& place, int templates) {
    if (templates >= kDeepestTemplate) {
      return false;
    }
    for (++place; place < script_.size(); ++place) {
      if (script_[place] == '\\') {
        ++place;
      } else if (script_[place] == '`') {
        ++place;
        return true;
      } else if (script_.substr(place).starts_with("${")) {
        place += 2;
        if (!Read(place, templates + 1, nullptr) || place >= script_.size()) {
          return false;
        }
      }
    }
    return false;
  }

  const std::string_view script_;
};

bool IsClosing(std::string_view sign) {
  return sign == ")" || sign == "]" || sign == "}";
}

// Whether a new line before |rest| does not end a statement, because this goes
// on with it.
bool GoesOn(std::string_view rest) {
  if (rest.starts_with("++") || rest.starts_with("--")) {
    return false;
  }
  return rest.starts_with("!=") ||
         std::string_view("([`+-/*%.,?:=<>&|^").find(rest[0]) !=
             std::string_view::npos;
}

// Statements that are no expressions, or would be others as one: a function
// that is declared has a name for everything around it.
bool IsNoExpression(std::string_view word) {
  constexpr std::string_view kWords[] = {
      "{",       "function", "class",  "var",   "let",      "const",   "if",
      "else",    "for",      "while",  "do",    "switch",   "try",     "catch",
      "finally", "throw",    "return", "break", "continue", "debugger"};
  return IsAmong(word, kWords);
}

}  // namespace

std::vector<LastStatement> FindLastStatements(const std::string& script) {
  std::vector<Token> tokens = Splitter(script).Split();
  const auto text = [&script](const Token& token) {
    return std::string_view(script).substr(token.start,
                                           token.end - token.start);
  };
  while (!tokens.empty() && text(tokens.back()) == ";") {
    tokens.pop_back();
  }
  std::vector<LastStatement> found;
  for (size_t i = tokens.size(); i-- > 0 && found.size() < kMostPlaces;) {
    const Token& token = tokens[i];
    if (token.depth > 0 || IsClosing(text(token))) {
      continue;
    }
    if (text(token) == ";") {
      break;  // No expression has one.
    }
    const std::string_view before = i == 0 ? ";" : text(tokens[i - 1]);
    const bool goes_on = GoesOn(std::string_view(script).substr(token.start));
    const bool is_after_semicolon = before == ";";
    const bool is_after_block = before == "}";
    if (!is_after_semicolon && !is_after_block &&
        (goes_on || !token.on_new_line)) {
      continue;
    }
    if (IsNoExpression(text(token)) ||
        (text(token) == "async" && i + 1 < tokens.size() &&
         text(tokens[i + 1]) == "function")) {
      continue;
    }
    LastStatement statement;
    statement.start = token.start;
    statement.end = tokens.back().end;
    statement.head = i == 0 ? 0 : tokens[i - 1].end;
    statement.needs_closed_head =
        !is_after_semicolon && (goes_on || !token.on_new_line);
    found.push_back(statement);
  }
  return found;
}

}  // namespace t1000
