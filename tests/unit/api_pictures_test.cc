// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/pictures.h"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "fake_clock.h"
#include "feed/compose.h"
#include "feed/encode.h"

namespace t1000 {
namespace {

using std::chrono::milliseconds;

PictureOptions Options(const Json& parameters, bool local = false) {
  const auto read = ReadPictureOptions(parameters, local);
  if (const auto* const error = std::get_if<CommandError>(&read)) {
    ADD_FAILURE() << error->message;
    return {};
  }
  return std::get<PictureOptions>(read);
}

CommandError Problem(const Json& parameters, bool local = false) {
  const auto read = ReadPictureOptions(parameters, local);
  const auto* const error = std::get_if<CommandError>(&read);
  return error ? *error : CommandError{"none", "", {}};
}

// A picture in one color, blue, green, red and alpha.
void Show(TabFeed& feed,
          uint64_t sequence,
          int width,
          int height,
          uint8_t gray = 0x40,
          double scale = 1) {
  PictureInfo info;
  info.sequence = sequence;
  info.document = 9;
  info.capture_time_us = 1000 + sequence;
  info.width = width;
  info.height = height;
  info.stride = size_t{4} * width;
  info.scale = scale;
  feed.OnPicture(info, [gray](uint8_t* pixels, size_t size) {
    std::fill_n(pixels, size, gray);
    return true;
  });
}

FeedPicture Shown(int width, int height, double scale = 1) {
  TabFeed feed("t");
  Show(feed, 1, width, height, 0x40, scale);
  std::optional<FeedPicture> picture;
  feed.WhenPicture({}, [&picture](auto latest) { picture = latest; });
  return *picture;
}

// The description and the bytes of a message for the WebSocket.
std::pair<Json, std::string> Unpack(const ApiPacket& packet) {
  EXPECT_TRUE(packet.binary);
  size_t length = 0;
  for (int i = 0; i < 4; ++i) {
    length = length << 8 | static_cast<uint8_t>(packet.data.at(i));
  }
  return {ParseJson(packet.data.substr(4, length)).value_or(Json()),
          packet.data.substr(4 + length)};
}

TEST(ReadPictureOptionsTest, HasDefaults) {
  EXPECT_EQ(Options({{"tab", "t"}}, true).format, PictureFormat::kBgra);
  const PictureOptions options = Options({{"tab", "t"}});
  EXPECT_EQ(options.tab, "t");
  EXPECT_EQ(options.format, PictureFormat::kJpeg);
  EXPECT_EQ(options.limits, PictureLimits());
  EXPECT_EQ(options.rate, 30);
}

TEST(ReadPictureOptionsTest, TakesTheFirstFormatThatItHas) {
  EXPECT_EQ(Options({{"tab", "t"}, {"formats", {"h264", "jpeg", "bgra"}}}, true)
                .format,
            PictureFormat::kJpeg);
  const CommandError error =
      Problem({{"tab", "t"}, {"formats", {"h264", "bgra"}}});
  EXPECT_EQ(error.code, "no-format");
  EXPECT_EQ(error.details["formats"][0], "jpeg");
  EXPECT_EQ(Problem({{"tab", "t"}, {"formats", Json::array()}}).code,
            "no-format");
}

TEST(ReadPictureLimitsTest, HasNoneWithoutNumbers) {
  EXPECT_EQ(std::get<PictureLimits>(ReadPictureLimits(Json::object())),
            PictureLimits());
  EXPECT_EQ(std::get<PictureLimits>(
                ReadPictureLimits({{"max_width", 5}, {"max_height", 6}})),
            (PictureLimits{5, 6}));
}

TEST(ReadPictureOptionsTest, SaysWhatIsWrong) {
  const std::vector<std::pair<const char*, Json>> wrong = {
      {"tab", nullptr},   {"tab", 1},          {"formats", "jpeg"},
      {"formats", {1}},   {"max_width", 0},    {"max_width", 1.5},
      {"max_height", -1}, {"max_height", "1"}, {"rate", 0},
      {"rate", 61}};
  for (const auto& [name, value] : wrong) {
    Json parameters = {{"tab", "t"}};
    parameters[name] = value;
    const CommandError error = Problem(parameters);
    EXPECT_EQ(error.code, "bad-parameters") << name << value;
    EXPECT_EQ(error.details, Json({{"field", name}}));
  }
  EXPECT_EQ(Problem(Json::array()).code, "bad-parameters");
}

TEST(MakePictureTest, PutsPixelsIntoAFileThatNobodyCanChange) {
  const MadePicture made = MakePicture(
      Shown(20, 10, 2),
      {.tab = "t", .format = PictureFormat::kBgra, .tells_document = true},
      true, 7, 3);
  ASSERT_TRUE(made.message);
  EXPECT_EQ(made.about.size, (PictureSize{20, 10, 10, 5}));
  const Json message = *ParseJson(made.message->data);
  EXPECT_EQ(message["method"], "picture");
  EXPECT_EQ(message["params"], Json({{"subscription", 7},
                                     {"picture", 3},
                                     {"document", 9},
                                     {"format", "bgra"},
                                     {"size", 800},
                                     {"time_us", 1001},
                                     {"width", 20},
                                     {"height", 10},
                                     {"page_width", 10},
                                     {"page_height", 5}}));
  const int file = made.message->file.get();
  std::string pixels(801, 'x');
  EXPECT_EQ(pread(file, pixels.data(), pixels.size(), 0), 800);
  EXPECT_EQ(pixels, std::string(800, '\x40') + "x");
  EXPECT_EQ(pwrite(file, "y", 1, 0), -1);
  EXPECT_EQ(ftruncate(file, 0), -1);
}

TEST(MakePictureTest, PutsTheDescriptionInFrontOfTheImage) {
  for (const PictureFormat format : PictureFormatsFor(false)) {
    const MadePicture made =
        MakePicture(Shown(20, 10), {.tab = "t", .format = format}, false, 7, 3);
    ASSERT_TRUE(made.message);
    const auto [description, image] = Unpack(*made.message);
    EXPECT_EQ(description["format"], PictureFormatName(format));
    EXPECT_EQ(description["width"], 20);
    EXPECT_EQ(description["size"], image.size());
    EXPECT_TRUE(image.starts_with("\xff\xd8\xff") || image.starts_with("RIFF"))
        << PictureFormatName(format);
  }
}

TEST(MakePictureTest, ShowsWhatOneSeesAlsoWithoutACopy) {
  const PictureOptions options{.tab = "t", .format = PictureFormat::kJpeg};
  const auto file = [&options](const FeedPicture& picture) {
    const MadePicture made = MakePicture(picture, options, false, 1, 1);
    EXPECT_TRUE(made.message);
    return made.message ? Unpack(*made.message).second : "";
  };
  const auto expected = [](const FeedPicture& picture) {
    const std::vector<uint8_t> bytes = EncodeJpeg(Compose(picture));
    return std::string(bytes.begin(), bytes.end());
  };
  FeedPicture picture = Shown(40, 30);
  EXPECT_EQ(file(picture), expected(picture));
  const std::string page = file(picture);
  // Black, because Shown() is white on white.
  PictureInfo list = picture.page->info();
  list.surface = Surface::kDropDown;
  list.width = list.height = 10;
  list.stride = 40;
  picture.drop_down =
      PicturePool("t").Copy(list, [](uint8_t* pixels, size_t size) {
        for (size_t i = 0; i < size; ++i) {
          pixels[i] = i % 4 == 3 ? 255 : 0;
        }
        return true;
      });
  picture.drop_down_bounds = {5, 5, 10, 10};
  EXPECT_EQ(file(picture), expected(picture));
  EXPECT_NE(file(picture), page) << "with the list";
}

TEST(MakePictureTest, MakesLargePicturesFit) {
  const auto size = [](int max_width, int max_height) {
    return MakePicture(Shown(400, 200),
                       {.tab = "t", .limits = {max_width, max_height}}, false,
                       1, 1)
        .about.size;
  };
  EXPECT_EQ(size(100, 0), (PictureSize{100, 50, 400, 200}));
  EXPECT_EQ(size(0, 100), (PictureSize{200, 100, 400, 200}));
  EXPECT_EQ(size(100, 10), (PictureSize{20, 10, 400, 200}));
  EXPECT_EQ(size(1000, 1000), (PictureSize{400, 200, 400, 200}));
}

class PictureStreamTest : public testing::Test {
 protected:
  void Start(int rate = 60) {
    PictureStream::Host host;
    host.send = [this](const ApiMessage& message) {
      if (message->binary) {
        const auto [description, image] = Unpack(*message);
        got_.push_back("picture " + ToText(description["picture"]) + " of " +
                       ToText(description["width"]));
      } else {
        const Json json = *ParseJson(message->data);
        got_.push_back(json["method"].get<std::string>() + " " +
                       ToText(json["params"].value("width", Json(0))));
      }
    };
    host.period = [this] { return period_; };
    host.ask = [this](const FeedPicture&) { return answer_; };
    host.has_room = [this] { return has_room_; };
    host.sent = [this](uint64_t number, const SentPicture&) { sent_ = number; };
    host.dropped = [this] { ++dropped_; };
    host.ended = [this] { stream_.reset(); };
    PictureOptions options;
    options.rate = rate;
    stream_ = std::make_shared<PictureStream>(queue_, queue_, feed_, options,
                                              local_, 1, host);
    stream_->Start();
    queue_->RunDue();
  }

  void Draw(int width) {
    Show(*feed_, ++sequence_, width, 10);
    queue_->RunDue();
  }
  void Next() {
    stream_->AskForNext();
    queue_->RunDue();
  }
  void Pass(milliseconds time) {
    clock_.Advance(time);
    queue_->RunDue();
  }
  std::vector<std::string> Got() { return std::exchange(got_, {}); }

  using Lines = std::vector<std::string>;

  FakeClock clock_;
  const std::shared_ptr<TaskQueue> queue_ =
      std::make_shared<TaskQueue>(clock_.AsClock());
  const std::shared_ptr<TabFeed> feed_ = std::make_shared<TabFeed>("t");
  std::optional<uint64_t> period_ = 0;
  PictureAnswer answer_ = PictureAnswer::kShow;
  bool has_room_ = true;
  bool local_ = false;
  std::shared_ptr<PictureStream> stream_;
  uint64_t sequence_ = 0;
  uint64_t sent_ = 0;
  int dropped_ = 0;
  std::vector<std::string> got_;
};

TEST_F(PictureStreamTest, SendsThePictureThatIsThereAtOnce) {
  Draw(20);
  Start();
  EXPECT_EQ(Got(), (Lines{"pictures.resized 20", "picture 1 of 20"}));
  EXPECT_EQ(sent_, 1u);
}

TEST_F(PictureStreamTest, SendsTheFirstPictureWhenThereIsOne) {
  Start();
  EXPECT_EQ(Got(), Lines{});
  Draw(20);
  EXPECT_EQ(Got(), (Lines{"pictures.resized 20", "picture 1 of 20"}));
}

TEST_F(PictureStreamTest, SendsOnlyWhatWasAskedForAndOnlyTheNewest) {
  Draw(20);
  Start();
  Pass(milliseconds(100));
  Got();
  Draw(21);
  Draw(22);
  EXPECT_EQ(Got(), Lines{});
  Next();
  EXPECT_EQ(Got(), (Lines{"pictures.resized 22", "picture 2 of 22"}));
  Pass(milliseconds(100));
  Next();
  EXPECT_EQ(Got(), Lines{}) << "it is not new";
  Draw(22);
  EXPECT_EQ(Got(), Lines{"picture 3 of 22"}) << "the size is not new";
}

TEST_F(PictureStreamTest, CanHaveSeveralOnTheirWay) {
  Start();
  Next();
  for (int i = 0; i < 3; ++i) {
    Draw(20);
    Pass(milliseconds(100));
  }
  EXPECT_EQ(Got(), (Lines{"pictures.resized 20", "picture 1 of 20",
                          "picture 2 of 20"}));
}

TEST_F(PictureStreamTest, KeepsToTheRateAndSendsTheLastOne) {
  Draw(20);
  Start(10);
  Got();
  Next();
  Next();
  Draw(21);
  Pass(milliseconds(49));  // Half a step may come early.
  Draw(22);
  EXPECT_EQ(Got(), Lines{});
  Pass(milliseconds(1));
  EXPECT_EQ(Got(), (Lines{"pictures.resized 22", "picture 2 of 22"}));
  Draw(23);
  Pass(milliseconds(99));
  EXPECT_EQ(Got(), Lines{});
  Pass(milliseconds(1));
  EXPECT_EQ(Got(), (Lines{"pictures.resized 23", "picture 3 of 23"}));
}

TEST_F(PictureStreamTest, DoesNotHoldUpAPageThatKeepsToTheRateItself) {
  Start(10);
  for (const int late : {0, 3, 0, 5, 1, 0}) {
    Pass(milliseconds(late));
    Next();
    Draw(20);
    EXPECT_FALSE(Got().empty());
    Pass(milliseconds(100 - late));
  }
}

TEST_F(PictureStreamTest, SendsAStillPageAgainInItsNewSize) {
  Draw(20);
  Start();
  Pass(milliseconds(100));
  Got();
  Next();
  stream_->SetLimits({0, 0});
  Pass(milliseconds(100));
  EXPECT_EQ(Got(), Lines{}) << "nothing is different";
  stream_->SetLimits({10, 0});
  queue_->RunDue();
  EXPECT_EQ(Got(), (Lines{"pictures.resized 10", "picture 2 of 10"}));
  stream_->SetLimits({});
  Pass(milliseconds(100));
  EXPECT_EQ(Got(), Lines{}) << "nobody has asked for another one";
  Next();
  EXPECT_EQ(Got(), (Lines{"pictures.resized 20", "picture 3 of 20"}));
}

TEST_F(PictureStreamTest, DropsAPictureThatIsMadeForOtherLimits) {
  const auto slow = std::make_shared<TaskQueue>(clock_.AsClock());
  Draw(20);
  PictureStream::Host host;
  host.send = [this](const ApiMessage& message) {
    if (message->binary) {
      got_.push_back(ToText(Unpack(*message).first["width"]));
    }
  };
  host.period = [this] { return period_; };
  host.ask = [this](const FeedPicture&) { return answer_; };
  host.has_room = [] { return true; };
  host.sent = [](uint64_t, const SentPicture&) {};
  host.dropped = [this] { ++dropped_; };
  PictureOptions options;
  options.limits = {10, 0};
  stream_ = std::make_shared<PictureStream>(queue_, slow, feed_, options, false,
                                            1, host);
  stream_->Start();
  queue_->RunDue();
  stream_->SetLimits({15, 0});
  const auto finish = [&] {
    slow->RunDue();
    Pass(milliseconds(100));
  };
  finish();
  EXPECT_EQ(Got(), Lines{});
  EXPECT_EQ(dropped_, 1);
  // The page is still, and the client has asked for one picture only.
  finish();
  EXPECT_EQ(Got(), Lines{"15"});
  // One that has the right size in the end is as good as any other.
  Next();
  stream_->SetLimits({12, 0});
  queue_->RunDue();
  stream_->SetLimits({15, 0});
  stream_->SetLimits({12, 0});
  finish();
  EXPECT_EQ(Got(), Lines{"12"});
}

TEST_F(PictureStreamTest, WaitsForRoom) {
  has_room_ = false;
  Draw(20);
  Start();
  EXPECT_EQ(Got(), Lines{});
  has_room_ = true;
  stream_->Continue();
  queue_->RunDue();
  EXPECT_EQ(Got().size(), 2u);
}

TEST_F(PictureStreamTest, SendsNothingWhileItMustNotBeSeen) {
  period_ = std::nullopt;
  Draw(20);
  Start();
  Draw(21);
  EXPECT_EQ(Got(), Lines{});
  period_ = 2;
  stream_->Continue();
  queue_->RunDue();
  EXPECT_EQ(Got(), (Lines{"pictures.resized 21", "picture 1 of 21"}));
}

TEST_F(PictureStreamTest, DropsAPictureThatWasMadeWhenABlindfoldCame) {
  // It has been taken, but not been made yet.
  const auto slow = std::make_shared<TaskQueue>(clock_.AsClock());
  Draw(20);
  PictureStream::Host host;
  host.send = [this](const ApiMessage&) { got_.push_back("sent"); };
  host.period = [this] { return period_; };
  host.ask = [this](const FeedPicture&) { return answer_; };
  host.has_room = [] { return true; };
  host.sent = [](uint64_t, const SentPicture&) {};
  host.dropped = [this] { ++dropped_; };
  stream_ = std::make_shared<PictureStream>(queue_, slow, feed_,
                                            PictureOptions(), false, 1, host);
  stream_->Start();
  queue_->RunDue();
  period_ = std::nullopt;
  slow->RunDue();
  queue_->RunDue();
  EXPECT_EQ(Got(), Lines{});
  EXPECT_EQ(dropped_, 1);
  // Over again, and the client may have the picture.
  period_ = 2;
  Pass(milliseconds(100));
  stream_->Continue();
  slow->RunDue();
  queue_->RunDue();
  EXPECT_EQ(Got(), (Lines{"sent", "sent"}));
}

TEST_F(PictureStreamTest, WaitsForThePictureAfterAPrivateOne) {
  answer_ = PictureAnswer::kPrivate;
  Draw(20);
  Start();
  answer_ = PictureAnswer::kShow;
  Pass(std::chrono::seconds(1));
  stream_->Continue();
  queue_->RunDue();
  EXPECT_EQ(Got(), Lines{});
  EXPECT_FALSE(stream_->IsMaking());
  Draw(21);
  EXPECT_EQ(Got(), (Lines{"pictures.resized 21", "picture 1 of 21"}));
}

TEST_F(PictureStreamTest, AsksAgainForAPictureOfWhichNobodyKnowsYet) {
  answer_ = PictureAnswer::kNotYetKnown;
  Draw(20);
  Start();
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(Got(), Lines{});
  answer_ = PictureAnswer::kShow;
  Pass(milliseconds(50));
  EXPECT_EQ(Got(), (Lines{"pictures.resized 20", "picture 1 of 20"}));
}

// Nobody can open a file as long as this lives.
class NoMoreFiles {
 public:
  NoMoreFiles() {
    getrlimit(RLIMIT_NOFILE, &before_);
    const rlimit none{0, before_.rlim_max};
    setrlimit(RLIMIT_NOFILE, &none);
  }
  NoMoreFiles(const NoMoreFiles&) = delete;
  NoMoreFiles& operator=(const NoMoreFiles&) = delete;
  ~NoMoreFiles() { setrlimit(RLIMIT_NOFILE, &before_); }

 private:
  rlimit before_;
};

TEST_F(PictureStreamTest, TriesAgainLaterIfAPictureCannotBeMade) {
  Draw(20);
  local_ = true;
  {
    const NoMoreFiles none;
    Start();
    Pass(std::chrono::seconds(3));
  }
  EXPECT_EQ(Got(), Lines{});
  EXPECT_EQ(dropped_, 2) << "with a pause between them";
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(Got(), (Lines{"pictures.resized 20", "picture 20"}));
  EXPECT_EQ(sent_, 1u);
}

TEST_F(PictureStreamTest, SaysAtOnceThatTheTabIsGone) {
  Draw(20);
  Start();
  Got();
  feed_->End();
  queue_->RunDue();
  EXPECT_EQ(Got(), Lines{"pictures.ended 0"});
  EXPECT_FALSE(stream_);
}

TEST_F(PictureStreamTest, LeavesNothingBehind) {
  Draw(20);
  Start(1);
  Next();
  Draw(21);
  stream_.reset();
  Got();
  Draw(22);
  Pass(std::chrono::seconds(5));
  EXPECT_EQ(Got(), Lines{});
}

}  // namespace
}  // namespace t1000
