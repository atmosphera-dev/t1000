// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/file_commands.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "commands/acting.h"
#include "commands/base64.h"
#include "commands/schema_parts.h"
#include "commands/session_problems.h"
#include "core/utf8.h"

namespace t1000 {
namespace {

// About as much as page.read returns.
constexpr uint64_t kStandardChunk = 30000;

// A command on the files of one session, which is done at once.
CommandDefinition FilesCommand(
    const char* name,
    const char* description,
    PageUse page_use,
    const SessionServices& services,
    Json properties,
    Json required,
    std::function<CommandResult(SessionFiles&,
                                const Caller&,
                                const Json& parameters)> action) {
  CommandDefinition command;
  command.name = name;
  command.description = description;
  properties["session"] = SessionProperty();
  required.push_back("session");
  command.schema = ObjectSchema(std::move(properties), std::move(required));
  command.page_use = page_use;
  command.handler = [services, page_use, action = std::move(action)](
                        const CommandCall& call, const CommandDone& reply) {
    const auto use = [action, reply, caller = call.caller,
                      parameters = call.parameters](
                         const std::shared_ptr<SessionFiles>& files) {
      reply(files ? action(*files, caller, parameters) : SessionNotOpen());
    };
    if (page_use != PageUse::kAct) {
      return services.manager->GetFiles(call.session, use);
    }
    Act(
        services, call, reply,
        [use, session = call.session](SessionActions& actions) {
          use(actions.FilesOf(session));
        },
        [caller = call.caller, session = call.session,
         picker = call.parameters.value("picker", PickerId{0})](
            SessionActions& actions) -> std::string {
          const auto files = actions.FilesOf(session);
          return files ? files->TabOfPicker(caller, picker) : "";
        });
  };
  return command;
}

const char* StateName(DownloadState state) {
  switch (state) {
    case DownloadState::kRunning:
      return "running";
    case DownloadState::kComplete:
      return "complete";
    case DownloadState::kFailed:
      return "failed";
  }
  return "unknown";
}

const char* FailureText(DownloadFailure failure) {
  switch (failure) {
    case DownloadFailure::kTooLarge:
      return "There is no room for it. Free some with download.remove.";
    case DownloadFailure::kInterrupted:
      return "The connection or the server broke it off.";
    case DownloadFailure::kCancelled:
      return "It was cancelled.";
    case DownloadFailure::kPageGone:
      return "Its page went away. Stay on the page until it is complete.";
  }
  return "Unknown.";
}

CommandResult UnknownDownload() {
  return Failed("unknown-download",
                "There is no such download. See them with download.list.");
}

Json DownloadProperty() {
  return NumberProperty("Its number, from download.list or an event.");
}

Json PickerProperty() {
  return NumberProperty("Its number, from the event filepicker.opened.");
}

CommandResult DescribeReadError(const DownloadChunk& chunk) {
  switch (*chunk.error) {
    case ReadDownloadError::kUnknownDownload:
      return UnknownDownload();
    case ReadDownloadError::kNotComplete:
      return Failed("not-complete",
                    "The download is still running, or has failed. See which "
                    "with download.list.");
    case ReadDownloadError::kBadOffset:
      return Failed("bad-parameters",
                    "The file has only " + std::to_string(chunk.file_size) +
                        " bytes, so there is nothing at this offset.");
  }
  std::abort();
}

CommandDefinition ListDownloadsCommand(const SessionServices& services) {
  return FilesCommand(
      "download.list",
      "Lists the files that pages of this session have downloaded or are "
      "downloading. To wait for one, wait with until \"event\" and event "
      "\"download.ended\". Get its contents with download.read.",
      PageUse::kSee, services, Json::object(), Json::array(),
      [](SessionFiles& files, const Caller& caller, const Json&) {
        return DescribeDownloads(files.ListDownloads(caller));
      });
}

CommandDefinition ReadDownloadCommand(const SessionServices& services) {
  return FilesCommand(
      "download.read",
      "Returns the contents of a complete download: text as it is, anything "
      "else in base64. A long file comes in parts; the answer says where the "
      "next one starts.",
      PageUse::kSee, services,
      {{"download", DownloadProperty()},
       {"offset", NumberProperty("Where to start, in bytes. Without it: 0.")},
       {"size", NumberProperty("How many bytes at most. Without it: " +
                               std::to_string(kStandardChunk) + ".")}},
      {"download"},
      [](SessionFiles& files, const Caller& caller, const Json& parameters) {
        const uint64_t offset = parameters.value("offset", uint64_t{0});
        return DescribeChunk(
            files.ReadDownload(caller, parameters["download"], offset,
                               parameters.value("size", kStandardChunk)),
            offset);
      });
}

CommandDefinition RemoveDownloadCommand(const SessionServices& services) {
  return FilesCommand(
      "download.remove",
      "Removes a download and frees its room; one that is running is "
      "cancelled. Only needed when a session downloads a lot.",
      PageUse::kAct, services, {{"download", DownloadProperty()}}, {"download"},
      [](SessionFiles& files, const Caller& caller, const Json& parameters) {
        return files.RemoveDownload(caller, parameters["download"])
                   ? Succeeded(Json::object())
                   : UnknownDownload();
      });
}

// The files, or what is wrong with them.
struct GivenFiles {
  std::vector<UploadFile> files;
  std::string problem;
};

GivenFiles ReadFiles(const Json& list) {
  GivenFiles given;
  for (const Json& item : list) {
    UploadFile file;
    file.name = item["name"];
    file.type = item.value("type", "");
    if (item.contains("text") == item.contains("base64")) {
      given.problem = "The file " + ToText(item["name"]) +
                      " needs either a text or a base64, not both.";
      return given;
    }
    if (item.contains("text")) {
      file.content = item["text"];
    } else if (auto bytes =
                   FromBase64(item["base64"].get_ref<const std::string&>())) {
      file.content = std::move(*bytes);
    } else {
      given.problem =
          "The base64 of the file " + ToText(item["name"]) + " is not valid.";
      return given;
    }
    given.files.push_back(std::move(file));
  }
  return given;
}

CommandDefinition AnswerPickerCommand(const SessionServices& services) {
  const Json file = ObjectSchema(
      {{"name", TextProperty("Like \"photo.png\". For a folder, with its path: "
                             "\"photos/2026/photo.png\".")},
       {"text", TextProperty("The contents, if they are text.")},
       {"base64", TextProperty("The contents in base64, if they are not.")},
       {"type", TextProperty("The MIME type. Without it, the browser goes by "
                             "the name.")}},
      {"name"});
  return FilesCommand(
      "files.answer",
      "Gives files to a page that asks for them. First press the page's upload "
      "button; the event filepicker.opened then has the number of the picker "
      "and what it accepts.",
      PageUse::kAct, services,
      {{"picker", PickerProperty()},
       {"files", ListProperty("The files. A picker of the kind \"file\" takes "
                              "one.",
                              file)}},
      {"picker", "files"},
      [](SessionFiles& files, const Caller& caller, const Json& parameters) {
        GivenFiles given = ReadFiles(parameters["files"]);
        if (!given.problem.empty()) {
          return AlwaysVisible(Failed("bad-parameters", given.problem));
        }
        const bool is_private = files.IsPrivatePicker(parameters["picker"]);
        const auto error = files.AnswerPicker(caller, parameters["picker"],
                                              std::move(given.files));
        CommandResult result =
            error ? DescribePickerError(*error)
                  : Succeeded({{"next",
                                "Read the page to see that it took the "
                                "files."}});
        // The error tells what the page wanted.
        result.is_private = is_private && caller.kind == CallerKind::kPerson;
        return result;
      });
}

CommandDefinition RefusePickerCommand(const SessionServices& services) {
  return FilesCommand(
      "files.refuse",
      "Closes a file picker without giving any file, as a person would with "
      "Cancel.",
      PageUse::kAct, services, {{"picker", PickerProperty()}}, {"picker"},
      [](SessionFiles& files, const Caller& caller, const Json& parameters) {
        return files.RefusePicker(caller, parameters["picker"])
                   ? Succeeded(Json::object())
                   : DescribePickerError(PickerError::kUnknownPicker);
      });
}

CommandDefinition ReadClipboardCommand(const SessionServices& services) {
  return FilesCommand(
      "clipboard.read",
      "Returns what was copied in this session, for example by "
      "a page's \"Copy\" "
      "button. The copy comes a moment after the press: wait for it with until "
      "\"event\" and event \"clipboard.written\". Every session has a "
      "clipboard of its own.",
      PageUse::kSee, services, Json::object(), Json::array(),
      [](SessionFiles& files, const Caller& caller, const Json&) {
        return DescribeClipboard(files.ReadClipboard(caller));
      });
}

CommandDefinition WriteClipboardCommand(const SessionServices& services) {
  return FilesCommand(
      "clipboard.write",
      "Puts text into the clipboard of this session, to paste it into a page "
      "with Control+V. To fill in a field, page.type is simpler.",
      PageUse::kAct, services,
      {{"text", TextProperty("The text.")},
       {"html", TextProperty("The same with its format, for pages that take "
                             "that.")}},
      {"text"},
      [](SessionFiles& files, const Caller& caller, const Json& parameters) {
        ClipboardContents contents;
        contents.formats["text/plain"] = parameters["text"];
        if (parameters.contains("html")) {
          contents.formats["text/html"] = parameters["html"];
        }
        // The names of the formats are right, so there is only one error.
        return files.WriteClipboard(caller, std::move(contents))
                   ? Failed("too-large",
                            "The clipboard holds at most " +
                                std::to_string(kClipboardLimit >> 20) +
                                " MB. It still has what it had.")
                   : Succeeded(Json::object());
      });
}

}  // namespace

std::optional<size_t> FindTextSize(std::string_view bytes) {
  if (bytes.find('\0') != std::string_view::npos) {
    return std::nullopt;
  }
  const size_t size = ValidUtf8Size(bytes);
  const std::string_view left = bytes.substr(size);
  return left.empty() || IsCutCharacter(left) ? std::optional(size)
                                              : std::nullopt;
}

CommandResult DescribeDownloads(const std::vector<DownloadInfo>& downloads) {
  Json list = Json::array();
  bool has_private = false;
  for (const DownloadInfo& download : downloads) {
    has_private |= IsPrivate(download.periods);
    Json described = {
        {"download", download.id},     {"tab", download.tab},
        {"name", download.offer.name}, {"type", download.offer.type},
        {"url", download.offer.url},   {"state", StateName(download.state)},
        {"size", download.size}};
    if (download.failure) {
      described["reason"] = FailureText(*download.failure);
    }
    list.push_back(std::move(described));
  }
  CommandResult result = Succeeded({{"downloads", std::move(list)}});
  result.is_private = has_private;
  return result;
}

CommandResult DescribeChunk(const DownloadChunk& chunk, uint64_t offset) {
  CommandResult result =
      chunk.error
          ? DescribeReadError(chunk)
          : Succeeded({{"offset", offset}, {"file_size", chunk.file_size}});
  result.is_private = chunk.is_private;
  if (result.error) {
    return result;
  }
  uint64_t end = offset + chunk.bytes.size();
  const auto text_size = FindTextSize(chunk.bytes);
  // Only a character that goes on in the next part may be cut. A part so small
  // that not even one character fits is not told as text.
  const bool is_text = text_size && (*text_size == chunk.bytes.size() ||
                                     (*text_size > 0 && end < chunk.file_size));
  if (is_text) {
    end = offset + *text_size;
    result.value["text"] = chunk.bytes.substr(0, *text_size);
  } else {
    result.value["base64"] = ToBase64(chunk.bytes);
  }
  if (end < chunk.file_size) {
    result.value["next_offset"] = end;
  }
  return result;
}

CommandResult DescribePickerError(PickerError error) {
  switch (error) {
    case PickerError::kUnknownPicker:
      return Failed("unknown-picker",
                    "No page waits for this. It was answered already, or its "
                    "page went away. Press the page's upload button again.");
    case PickerError::kNoFiles:
      return Failed("no-files",
                    "Give at least one file, or call files.refuse.");
    case PickerError::kTooManyFiles:
      return Failed("too-many-files", "The page takes only one file here.");
    case PickerError::kBadName:
      return Failed("bad-name",
                    "A name is empty or not allowed. Without a folder it must "
                    "have no \"/\"; for a folder it looks like "
                    "\"photos/a.png\".");
    case PickerError::kSameName:
      return Failed("same-name",
                    "Two files have the same name. Give each its own.");
    case PickerError::kSeveralFolders:
      return Failed("several-folders",
                    "The page takes one folder. Start all names with the same "
                    "one, like \"photos/a.png\" and \"photos/b.png\".");
    case PickerError::kTooDeep:
      return Failed("too-deep", "At most " + std::to_string(kMaxFolderDepth) +
                                    " folders can be inside each other.");
  }
  std::abort();
}

CommandResult DescribeClipboard(const ClipboardView& clipboard) {
  if (!clipboard.contents) {
    return Succeeded({{"empty", true}});  // For this caller.
  }
  CommandResult result = Succeeded(Json::object());
  result.is_private = clipboard.is_private;
  Json formats = Json::array();
  for (const auto& [format, content] : clipboard.contents->formats) {
    formats.push_back(format);
    if (format == "text/plain") {
      result.value["text"] = content;
    } else if (format == "text/html") {
      result.value["html"] = content;
    }
  }
  if (formats.empty()) {
    return Succeeded({{"empty", true}});
  }
  if (!result.value.contains("text")) {
    result.value["formats"] = std::move(formats);
  }
  return result;
}

void RegisterFileCommands(CommandRegistry& registry,
                          const SessionServices& services) {
  for (CommandDefinition (*const create)(const SessionServices&) :
       {ListDownloadsCommand, ReadDownloadCommand, RemoveDownloadCommand,
        AnswerPickerCommand, RefusePickerCommand, ReadClipboardCommand,
        WriteClipboardCommand}) {
    if (registry.Register(create(services))) {
      std::abort();
    }
  }
}

}  // namespace t1000
