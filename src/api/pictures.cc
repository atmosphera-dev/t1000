// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/pictures.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <string_view>
#include <utility>

#include "api/frames.h"
#include "api/protocol.h"
#include "feed/compose.h"
#include "feed/crop.h"
#include "feed/encode.h"

namespace t1000 {
namespace {

constexpr int kMaxRate = 60;
// Until another try if a picture could not be made.
constexpr std::chrono::seconds kRetryPause(1);

CommandError BadParameter(const std::string& field, std::string message) {
  return {"bad-parameters", std::move(message), {{"field", field}}};
}

// A whole number from |min| to |max| in |parameters|, or |standard| if there is
// none. Nothing if it is something else.
std::optional<int> ReadNumber(const Json& parameters,
                              const char* name,
                              int min,
                              int max,
                              int standard) {
  const auto found = parameters.find(name);
  if (found == parameters.end()) {
    return standard;
  }
  if (!found->is_number()) {
    return std::nullopt;
  }
  const double number = found->get<double>();
  if (number != std::floor(number) || number < min || number > max) {
    return std::nullopt;
  }
  return static_cast<int>(number);
}

Json Names(const std::vector<PictureFormat>& formats) {
  Json names = Json::array();
  for (const PictureFormat format : formats) {
    names.push_back(PictureFormatName(format));
  }
  return names;
}

std::string_view ViewOf(const std::vector<uint8_t>& bytes) {
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

// By how much a picture has to become smaller, or 1.
double FactorFor(int width, int height, const PictureLimits& limits) {
  double factor = 1;
  if (limits.width > 0) {
    factor = std::min(factor, double(limits.width) / width);
  }
  if (limits.height > 0) {
    factor = std::min(factor, double(limits.height) / height);
  }
  return factor;
}

Image Fit(Image image, const PictureOptions& options) {
  const double factor = FactorFor(image.width, image.height, options.limits);
  if (factor == 1) {
    return image;
  }
  const int longest = std::max(image.width, image.height);
  return Shrink(std::move(image),
                std::max(1, static_cast<int>(std::floor(longest * factor))));
}

std::vector<uint8_t> Encode(Image image, PictureFormat format) {
  switch (format) {
    case PictureFormat::kBgra:
      return std::move(image.pixels);
    case PictureFormat::kJpeg:
      return EncodeJpeg(image);
    case PictureFormat::kWebp:
      return EncodeWebp(image);
  }
  return {};
}

// Shared memory with |bytes| that nobody can change any more. Empty if there is
// none to be had.
UniqueFd SealedFile(std::string_view bytes) {
  UniqueFd file(memfd_create("t1000-picture", MFD_CLOEXEC | MFD_ALLOW_SEALING));
  while (file && !bytes.empty()) {
    const ssize_t size = write(file.get(), bytes.data(), bytes.size());
    if (size <= 0) {
      return UniqueFd();
    }
    bytes.remove_prefix(size);
  }
  if (file &&
      fcntl(file.get(), F_ADD_SEALS,
            F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL) != 0) {
    return UniqueFd();
  }
  return file;
}

Json SizeJson(const PictureSize& size) {
  return {{"width", size.width},
          {"height", size.height},
          {"page_width", size.page_width},
          {"page_height", size.page_height}};
}

ApiMessage Pack(const Json& description, std::string_view bytes, bool local) {
  ApiPacket packet;
  if (local) {
    packet.data = ToText(
        {{"jsonrpc", "2.0"}, {"method", "picture"}, {"params", description}});
    packet.file = SealedFile(bytes);
    return packet.file ? std::make_shared<const ApiPacket>(std::move(packet))
                       : nullptr;
  }
  const std::string text = ToText(description);
  const auto length = FrameHeader(text.size());
  packet.binary = true;
  packet.data.reserve(length.size() + text.size() + bytes.size());
  packet.data.append(length.begin(), length.end());
  packet.data.append(text).append(bytes);
  return std::make_shared<const ApiPacket>(std::move(packet));
}

}  // namespace

std::vector<PictureFormat> PictureFormatsFor(bool local) {
  std::vector<PictureFormat> formats = {PictureFormat::kJpeg};
  if (local) {
    formats.insert(formats.begin(), PictureFormat::kBgra);
  }
  if (CanEncodeWebp()) {
    formats.push_back(PictureFormat::kWebp);
  }
  return formats;
}

const char* PictureFormatName(PictureFormat format) {
  switch (format) {
    case PictureFormat::kBgra:
      return "bgra";
    case PictureFormat::kJpeg:
      return "jpeg";
    case PictureFormat::kWebp:
      return "webp";
  }
  return "unknown";
}

std::variant<PictureLimits, CommandError> ReadPictureLimits(
    const Json& parameters) {
  constexpr int kMaxSide = 1 << 20;
  const auto width = ReadNumber(parameters, "max_width", 1, kMaxSide, 0);
  const auto height = ReadNumber(parameters, "max_height", 1, kMaxSide, 0);
  if (!width || !height) {
    return BadParameter(width ? "max_height" : "max_width",
                        "\"max_width\" and \"max_height\" must be whole "
                        "numbers of pixels, at least 1.");
  }
  return PictureLimits{*width, *height};
}

std::variant<PictureOptions, CommandError> ReadPictureOptions(
    const Json& parameters,
    bool local) {
  if (!parameters.is_object()) {
    return CommandError{
        "bad-parameters", "The parameters must be an object.", {}};
  }
  PictureOptions options;
  const Json tab = parameters.value("tab", Json());
  if (!tab.is_string()) {
    return BadParameter("tab", "\"tab\" must be the tab to watch.");
  }
  options.tab = tab;
  const auto limits = ReadPictureLimits(parameters);
  if (const auto* const error = std::get_if<CommandError>(&limits)) {
    return *error;
  }
  options.limits = std::get<PictureLimits>(limits);
  const auto rate = ReadNumber(parameters, "rate", 1, kMaxRate, options.rate);
  if (!rate) {
    return BadParameter("rate", "\"rate\" must be a whole number from 1 to " +
                                    std::to_string(kMaxRate) + ".");
  }
  options.rate = *rate;
  const std::vector<PictureFormat> offered = PictureFormatsFor(local);
  options.format = offered.front();
  const auto wanted = parameters.find("formats");
  if (wanted == parameters.end()) {
    return options;
  }
  if (!wanted->is_array() ||
      !std::all_of(wanted->begin(), wanted->end(),
                   [](const Json& name) { return name.is_string(); })) {
    return BadParameter("formats",
                        "\"formats\" must be a list of names, like "
                        "[\"jpeg\"].");
  }
  for (const Json& name : *wanted) {
    for (const PictureFormat format : offered) {
      if (name == PictureFormatName(format)) {
        options.format = format;
        return options;
      }
    }
  }
  return CommandError{"no-format",
                      "T1000 has none of these formats for this connection.",
                      {{"formats", Names(offered)}}};
}

MadePicture MakePicture(const FeedPicture& picture,
                        const PictureOptions& options,
                        bool local,
                        uint64_t subscription,
                        uint64_t number) {
  const PictureInfo& info = picture.page->info();
  MadePicture made;
  made.about.document = info.document;
  made.about.size = {info.width, info.height,
                     static_cast<int>(std::lround(info.width / info.scale)),
                     static_cast<int>(std::lround(info.height / info.scale))};
  std::vector<uint8_t> bytes;
  if (options.format == PictureFormat::kJpeg && !picture.drop_down &&
      FactorFor(info.width, info.height, options.limits) == 1) {
    // The usual case, up to 60 times a second: no copy in between.
    bytes = EncodeJpeg(PixelRows{picture.page->pixels(), info.width,
                                 info.height, info.stride});
  } else if (Image image = Compose(picture); !image.pixels.empty()) {
    image = Fit(std::move(image), options);
    made.about.size.width = image.width;
    made.about.size.height = image.height;
    bytes = Encode(std::move(image), options.format);
  }
  if (bytes.empty()) {
    return made;
  }
  Json description = SizeJson(made.about.size);
  description["subscription"] = subscription;
  description["picture"] = number;
  description["format"] = PictureFormatName(options.format);
  description["size"] = bytes.size();
  if (options.tells_document) {
    description["document"] = info.document;
  }
  made.message = Pack(description, ViewOf(bytes), local);
  return made;
}

PictureStream::PictureStream(std::shared_ptr<TaskQueue> core,
                             std::shared_ptr<TaskQueue> background,
                             std::shared_ptr<TabFeed> feed,
                             const PictureOptions& options,
                             bool local,
                             uint64_t subscription,
                             Host host)
    : core_(std::move(core)),
      background_(std::move(background)),
      feed_(std::move(feed)),
      options_(options),
      local_(local),
      subscription_(subscription),
      host_(std::move(host)),
      not_before_(core_->Now() - std::chrono::seconds(1)) {}

PictureStream::~PictureStream() {
  if (subscriber_) {
    feed_->Unsubscribe(*subscriber_);
  }
  if (timer_) {
    core_->Cancel(*timer_);
  }
}

void PictureStream::Start() {
  Follow();
  AskForNext();
}

void PictureStream::Follow() {
  if (subscriber_) {
    feed_->Unsubscribe(*subscriber_);
  }
  subscriber_ = feed_->Subscribe([core = core_, weak = weak_from_this()] {
    // On whatever thread the picture came.
    core->Post([weak] {
      if (const auto stream = weak.lock()) {
        stream->has_news_ = true;
        stream->Continue();
      }
    });
  });
  has_news_ = true;  // There may be a picture already.
}

void PictureStream::AskForNext() {
  ++asked_;
  Continue();
}

void PictureStream::SetLimits(const PictureLimits& limits) {
  if (limits == options_.limits) {
    return;
  }
  options_.limits = limits;
  Follow();
  Continue();
}

void PictureStream::Continue() {
  if (making_) {
    return;
  }
  if (feed_->HasEnded()) {
    return End();
  }
  if (timer_ || !has_news_ || asked_ == 0 || !host_.has_room()) {
    return;
  }
  const auto period = host_.period();
  if (!period) {
    return;
  }
  if (core_->Now() < not_before_) {
    return ContinueIn(not_before_ - core_->Now());
  }
  has_news_ = false;
  TabFeed::News news = feed_->Take(*subscriber_);
  if (!news.picture) {
    return;
  }
  switch (host_.ask(*news.picture)) {
    case PictureAnswer::kShow:
      return Make(*std::move(news.picture), *period);
    case PictureAnswer::kPrivate:
      return;  // The feed will tell of the next one.
    case PictureAnswer::kNotYetKnown:
      Follow();
      return ContinueIn(ShownPictures::kAskAgain);
  }
}

void PictureStream::ContinueIn(TaskQueue::Duration time) {
  timer_ = core_->PostDelayed(time, [weak = weak_from_this()] {
    if (const auto stream = weak.lock()) {
      stream->timer_.reset();
      stream->Continue();
    }
  });
}

void PictureStream::End() {
  const auto self = shared_from_this();  // The host may let go of it.
  host_.send(
      ApiNotification("pictures.ended", {{"subscription", subscription_}}));
  host_.ended();
}

void PictureStream::Make(FeedPicture picture, uint64_t period) {
  making_ = true;
  // One that comes a little late does not move the next ones, or a page that
  // draws as often as the client wants would always just miss its turn.
  const TaskQueue::Duration step =
      TaskQueue::Duration(std::chrono::seconds(1)) / options_.rate;
  not_before_ = std::max(not_before_, core_->Now() - step / 2) + step;
  background_->Post([core = core_, weak = weak_from_this(),
                     picture = std::move(picture), options = options_,
                     local = local_, subscription = subscription_,
                     number = last_number_ + 1, period] {
    const MadePicture made =
        MakePicture(picture, options, local, subscription, number);
    core->Post([weak, made, period, limits = options.limits] {
      if (const auto stream = weak.lock()) {
        stream->Made(made, period, limits);
      }
    });
  });
}

void PictureStream::Made(const MadePicture& made,
                         uint64_t period,
                         const PictureLimits& limits) {
  making_ = false;
  if (host_.period() != period || limits != options_.limits) {
    // It may show what the client must not see, or has a size that nobody wants
    // any more. If the page is still, no other one would follow it.
    Follow();
    host_.dropped();
  } else if (!made.message) {
    // There was no memory or no file for it, which may be better soon.
    Follow();
    not_before_ = core_->Now() + kRetryPause;
    host_.dropped();
  } else {
    ++last_number_;
    --asked_;
    if (last_size_ != made.about.size) {
      last_size_ = made.about.size;
      Json size = SizeJson(made.about.size);
      size["subscription"] = subscription_;
      host_.send(ApiNotification("pictures.resized", std::move(size)));
    }
    host_.sent(last_number_, made.about);
    host_.send(made.message);
  }
  Continue();
}

}  // namespace t1000
