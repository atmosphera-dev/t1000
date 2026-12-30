// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "graphics/card_reader.h"

// Keeps X11 out.
#define EGL_NO_X11
#define EGL_EGLEXT_PROTOTYPES 0

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
// After the other one.
#include <GLES2/gl2ext.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cstring>
#include <functional>
#include <future>
#include <string_view>
#include <utility>

struct gbm_device;

namespace t1000 {
namespace {

// "AR24", the order of the bytes that Picture has.
constexpr uint32_t kArgb8888 = 0x34325241;
// DRM's word for a layout that nobody has told.
constexpr uint64_t kUnknownModifier = (uint64_t{1} << 56) - 1;
constexpr size_t kMostPlanes = 4;

// A card that has not finished by then will not.
constexpr int kFenceLimitMs = 1000;
// After a failure, so that a broken card does not keep us busy.
constexpr std::chrono::seconds kPauseAfterFailure{1};

// What we use of libgbm. Its header is in another package on most systems.
using CreateGbmDevice = gbm_device* (*)(int fd);
using DestroyGbmDevice = void (*)(gbm_device* device);

// Drivers do not like to be unloaded, so they stay.
constexpr int kOpenLibrary = RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE;

// Closes a library when it goes.
struct CloseLibrary {
  void operator()(void* library) const { dlclose(library); }
};
using Library = std::unique_ptr<void, CloseLibrary>;

// The functions by their names. libcef.so has some of the same names in it, and
// those are not for us, so they are looked up in the system's libraries only.
struct Functions {
  decltype(&eglGetProcAddress) GetProcAddress = nullptr;
  decltype(&eglInitialize) Initialize = nullptr;
  decltype(&eglTerminate) Terminate = nullptr;
  decltype(&eglBindAPI) BindApi = nullptr;
  decltype(&eglCreateContext) CreateContext = nullptr;
  decltype(&eglDestroyContext) DestroyContext = nullptr;
  decltype(&eglMakeCurrent) MakeCurrent = nullptr;
  decltype(&eglQueryString) QueryString = nullptr;
  decltype(&eglReleaseThread) ReleaseThread = nullptr;
  PFNEGLGETPLATFORMDISPLAYEXTPROC GetPlatformDisplay = nullptr;
  PFNEGLCREATEIMAGEKHRPROC CreateImage = nullptr;
  PFNEGLDESTROYIMAGEKHRPROC DestroyImage = nullptr;
  PFNGLEGLIMAGETARGETTEXTURE2DOESPROC ImageToTexture = nullptr;
  CreateGbmDevice CreateGbm = nullptr;
  DestroyGbmDevice DestroyGbm = nullptr;
  decltype(&glGetString) GetString = nullptr;
  decltype(&glGetError) GetError = nullptr;
  decltype(&glGenTextures) GenTextures = nullptr;
  decltype(&glDeleteTextures) DeleteTextures = nullptr;
  decltype(&glBindTexture) BindTexture = nullptr;
  decltype(&glTexParameteri) TexParameteri = nullptr;
  decltype(&glGenFramebuffers) GenFramebuffers = nullptr;
  decltype(&glDeleteFramebuffers) DeleteFramebuffers = nullptr;
  decltype(&glBindFramebuffer) BindFramebuffer = nullptr;
  decltype(&glFramebufferTexture2D) FramebufferTexture2D = nullptr;
  decltype(&glCheckFramebufferStatus) CheckFramebufferStatus = nullptr;
  decltype(&glPixelStorei) PixelStorei = nullptr;
  decltype(&glReadPixels) ReadPixels = nullptr;
};

template <typename Function>
bool Find(void* library, const char* name, Function& function) {
  function = reinterpret_cast<Function>(dlsym(library, name));
  return function != nullptr;
}

template <typename Function>
bool Find(const Functions& gl, const char* name, Function& function) {
  function = reinterpret_cast<Function>(gl.GetProcAddress(name));
  return function != nullptr;
}

// The first name that is missing, or null.
const char* FindAll(void* egl, void* gbm, Functions& to) {
#define T1000_FIND(from, name, member) \
  if (!Find(from, #name, to.member)) { \
    return #name;                      \
  }
  T1000_FIND(egl, eglGetProcAddress, GetProcAddress)
  T1000_FIND(egl, eglInitialize, Initialize)
  T1000_FIND(egl, eglTerminate, Terminate)
  T1000_FIND(egl, eglBindAPI, BindApi)
  T1000_FIND(egl, eglCreateContext, CreateContext)
  T1000_FIND(egl, eglDestroyContext, DestroyContext)
  T1000_FIND(egl, eglMakeCurrent, MakeCurrent)
  T1000_FIND(egl, eglQueryString, QueryString)
  T1000_FIND(egl, eglReleaseThread, ReleaseThread)
  T1000_FIND(gbm, gbm_create_device, CreateGbm)
  T1000_FIND(gbm, gbm_device_destroy, DestroyGbm)
  T1000_FIND(to, eglGetPlatformDisplayEXT, GetPlatformDisplay)
  T1000_FIND(to, eglCreateImageKHR, CreateImage)
  T1000_FIND(to, eglDestroyImageKHR, DestroyImage)
  T1000_FIND(to, glEGLImageTargetTexture2DOES, ImageToTexture)
  T1000_FIND(to, glGetString, GetString)
  T1000_FIND(to, glGetError, GetError)
  T1000_FIND(to, glGenTextures, GenTextures)
  T1000_FIND(to, glDeleteTextures, DeleteTextures)
  T1000_FIND(to, glBindTexture, BindTexture)
  T1000_FIND(to, glTexParameteri, TexParameteri)
  T1000_FIND(to, glGenFramebuffers, GenFramebuffers)
  T1000_FIND(to, glDeleteFramebuffers, DeleteFramebuffers)
  T1000_FIND(to, glBindFramebuffer, BindFramebuffer)
  T1000_FIND(to, glFramebufferTexture2D, FramebufferTexture2D)
  T1000_FIND(to, glCheckFramebufferStatus, CheckFramebufferStatus)
  T1000_FIND(to, glPixelStorei, PixelStorei)
  T1000_FIND(to, glReadPixels, ReadPixels)
#undef T1000_FIND
  return nullptr;
}

bool HasWord(const char* list, std::string_view word) {
  return list &&
         (" " + std::string(list) + " ").find(" " + std::string(word) + " ") !=
             std::string::npos;
}

// Whether the fence has passed, and not because the card gave up.
bool WaitFor(int fence) {
  pollfd waiting{fence, POLLIN, 0};
  int ready = 0;
  do {
    ready = poll(&waiting, 1, kFenceLimitMs);
  } while (ready < 0 && (errno == EINTR || errno == EAGAIN));
  sync_file_info info{};
  return ready == 1 && waiting.revents == POLLIN &&
         ioctl(fence, SYNC_IOC_FILE_INFO, &info) == 0 && info.status == 1;
}

// How many bytes |plane| has from its start to the end of its memory, or 0.
uint64_t BytesOf(const CardImage::Plane& plane) {
  const off_t end = plane.memory ? lseek(plane.memory.get(), 0, SEEK_END) : 0;
  return end > 0 && plane.offset < static_cast<uint64_t>(end)
             ? static_cast<uint64_t>(end) - plane.offset
             : 0;
}

// The words for eglCreateImageKHR().
std::vector<EGLint> DescribeImage(const CardImage& image) {
  struct Names {
    EGLint memory, offset, stride, low, high;
  };
  constexpr std::array<Names, kMostPlanes> kNames{{
      {EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE0_OFFSET_EXT,
       EGL_DMA_BUF_PLANE0_PITCH_EXT, EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
       EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT},
      {EGL_DMA_BUF_PLANE1_FD_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT,
       EGL_DMA_BUF_PLANE1_PITCH_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
       EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT},
      {EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE2_OFFSET_EXT,
       EGL_DMA_BUF_PLANE2_PITCH_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT,
       EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT},
      {EGL_DMA_BUF_PLANE3_FD_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT,
       EGL_DMA_BUF_PLANE3_PITCH_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT,
       EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT},
  }};
  std::vector<EGLint> words = {EGL_IMAGE_PRESERVED_KHR,  // Keep the pixels.
                               EGL_TRUE,
                               EGL_WIDTH,
                               image.width,
                               EGL_HEIGHT,
                               image.height,
                               EGL_LINUX_DRM_FOURCC_EXT,
                               static_cast<EGLint>(image.format)};
  for (size_t i = 0; i < image.planes.size(); ++i) {
    const CardImage::Plane& plane = image.planes[i];
    const Names& names = kNames[i];
    words.insert(words.end(), {names.memory, plane.memory.get(), names.offset,
                               static_cast<EGLint>(plane.offset), names.stride,
                               static_cast<EGLint>(plane.stride)});
    if (image.modifier != kUnknownModifier) {
      words.insert(words.end(),
                   {names.low, static_cast<EGLint>(image.modifier & UINT32_MAX),
                    names.high, static_cast<EGLint>(image.modifier >> 32)});
    }
  }
  words.push_back(EGL_NONE);
  return words;
}

// Calls |undo| when it goes.
class AtEnd {
 public:
  explicit AtEnd(std::function<void()> undo) : undo_(std::move(undo)) {}
  AtEnd(const AtEnd&) = delete;
  AtEnd& operator=(const AtEnd&) = delete;
  ~AtEnd() { undo_(); }

 private:
  const std::function<void()> undo_;
};

}  // namespace

bool IsReadable(const CardImage& image, size_t size) {
  if (image.format != kArgb8888 || image.width <= 0 || image.height <= 0 ||
      size != size_t{4} * image.width * image.height || image.planes.empty() ||
      image.planes.size() > kMostPlanes) {
    return false;
  }
  const uint64_t row = uint64_t{4} * image.width;
  const CardImage::Plane& pixels = image.planes.front();
  return std::all_of(image.planes.begin(), image.planes.end(),
                     [](const CardImage::Plane& plane) {
                       return plane.stride > 0 && plane.stride <= INT_MAX &&
                              plane.offset <= INT_MAX &&
                              plane.stride <= BytesOf(plane);
                     }) &&
         pixels.stride >= row &&
         uint64_t{pixels.stride} * (image.height - 1) + row <= BytesOf(pixels);
}

// A connection to the card, for the thread that has opened it.
class CardReader::Context {
 public:
  Context() = default;
  Context(const Context&) = delete;
  Context& operator=(const Context&) = delete;

  // Also ends what the card may still do with a picture.
  ~Context() {
    if (display_ != EGL_NO_DISPLAY) {
      gl_.MakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (context_ != EGL_NO_CONTEXT) {
        gl_.DestroyContext(display_, context_);
      }
      gl_.Terminate(display_);
      gl_.ReleaseThread();
    }
    if (gbm_device_) {
      gl_.DestroyGbm(gbm_device_);
    }
  }

  // Why it does not work, or "".
  std::string Open(const std::string& node) {
    card_ = UniqueFd(open(node.c_str(), O_RDWR | O_CLOEXEC));
    struct stat about{};
    if (!card_ || fstat(card_.get(), &about) != 0) {
      return std::strerror(errno);
    }
    if (!S_ISCHR(about.st_mode)) {
      return "is not a device";
    }
    device_ = about.st_rdev;
    egl_.reset(dlopen("libEGL.so.1", kOpenLibrary));
    gbm_.reset(dlopen("libgbm.so.1", kOpenLibrary));
    if (!egl_ || !gbm_) {
      return std::string(egl_ ? "libgbm.so.1" : "libEGL.so.1") +
             " is not installed";
    }
    if (const char* const missing = FindAll(egl_.get(), gbm_.get(), gl_)) {
      return std::string("its driver has no ") + missing + "()";
    }
    gbm_device_ = gl_.CreateGbm(card_.get());
    if (!gbm_device_) {
      return "there is no driver for it";
    }
    const EGLDisplay display =
        gl_.GetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm_device_, nullptr);
    if (display == EGL_NO_DISPLAY ||
        !gl_.Initialize(display, nullptr, nullptr)) {
      return "its driver does not start";
    }
    display_ = display;
    const char* const extensions = gl_.QueryString(display_, EGL_EXTENSIONS);
    for (const char* const needed :
         {"EGL_EXT_image_dma_buf_import",
          "EGL_EXT_image_dma_buf_import_modifiers", "EGL_KHR_no_config_context",
          "EGL_KHR_surfaceless_context"}) {
      if (!HasWord(extensions, needed)) {
        return std::string("its driver has no ") + needed;
      }
    }
    constexpr std::array<EGLint, 3> kVersion = {EGL_CONTEXT_CLIENT_VERSION, 3,
                                                EGL_NONE};
    if (gl_.BindApi(EGL_OPENGL_ES_API)) {
      context_ = gl_.CreateContext(display_, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT,
                                   kVersion.data());
    }
    if (context_ == EGL_NO_CONTEXT ||
        !gl_.MakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, context_)) {
      return "its driver has no OpenGL ES 3";
    }
    const auto text = [this](GLenum name) {
      const GLubyte* const found = gl_.GetString(name);
      return std::string(found ? reinterpret_cast<const char*>(found) : "");
    };
    const std::string renderer = text(GL_RENDERER);
    for (const char* const software : {"llvmpipe", "softpipe", "SwiftShader"}) {
      if (renderer.find(software) != std::string::npos) {
        return "its driver draws on the CPU (" + renderer + ")";
      }
    }
    if (!HasWord(text(GL_EXTENSIONS).c_str(), "GL_EXT_read_format_bgra")) {
      return "its driver has no GL_EXT_read_format_bgra";
    }
    return "";
  }

  uint64_t device() const { return device_; }

  // The image must be readable and finished.
  bool Read(const CardImage& image, uint8_t* pixels) {
    const EGLImageKHR source =
        gl_.CreateImage(display_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT,
                        nullptr, DescribeImage(image).data());
    if (source == EGL_NO_IMAGE_KHR) {
      return false;
    }
    const AtEnd free_source([&] { gl_.DestroyImage(display_, source); });
    GLuint texture = 0;
    gl_.GenTextures(1, &texture);
    const AtEnd free_texture([&] { gl_.DeleteTextures(1, &texture); });
    gl_.BindTexture(GL_TEXTURE_2D, texture);
    gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl_.ImageToTexture(GL_TEXTURE_2D, source);
    GLuint framebuffer = 0;
    gl_.GenFramebuffers(1, &framebuffer);
    const AtEnd free_framebuffer(
        [&] { gl_.DeleteFramebuffers(1, &framebuffer); });
    gl_.BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                             GL_TEXTURE_2D, texture, 0);
    if (gl_.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
      return false;
    }
    // Straight into our memory, not through a buffer of the card: Intel's
    // driver copies to where the CPU reads fast by itself, and takes 1.4 ms
    // instead of 6 for 1280x800.
    gl_.PixelStorei(GL_PACK_ALIGNMENT, 4);
    gl_.ReadPixels(0, 0, image.width, image.height, GL_BGRA_EXT,
                   GL_UNSIGNED_BYTE, pixels);
    return gl_.GetError() == GL_NO_ERROR;
  }

 private:
  // The last to go is what the others are made of.
  Library egl_;
  Library gbm_;
  UniqueFd card_;
  Functions gl_;
  uint64_t device_ = 0;
  gbm_device* gbm_device_ = nullptr;
  EGLDisplay display_ = EGL_NO_DISPLAY;
  EGLContext context_ = EGL_NO_CONTEXT;
};

CardReader::Opened CardReader::Open(const std::string& node) {
  std::shared_ptr<CardReader> reader(new CardReader(node));
  std::promise<std::string> opened;
  reader->thread_.queue()->Post(
      [&] { opened.set_value(reader->OpenContext()); });
  std::string error = opened.get_future().get();
  if (!error.empty()) {
    return {nullptr, std::move(error)};
  }
  return {std::move(reader), ""};
}

CardReader::CardReader(std::string node) : node_(std::move(node)) {}

CardReader::~CardReader() {
  // On its thread, like all that was done with it.
  thread_.queue()->Post([this] { context_.reset(); });
  thread_.Stop();
}

std::string CardReader::OpenContext() {
  auto context = std::make_unique<Context>();
  std::string error = context->Open(node_);
  if (error.empty()) {
    context_ = std::move(context);
  }
  return error;
}

bool CardReader::Read(const CardImage& image, uint8_t* pixels, size_t size) {
  std::promise<bool> read;
  return thread_.queue()->Post([&] {
    read.set_value(ReadThere(image, pixels, size));
  }) && read.get_future().get();
}

bool CardReader::ReadThere(const CardImage& image,
                           uint8_t* pixels,
                           size_t size) {
  const auto now = std::chrono::steady_clock::now();
  if (!context_ && (!failed_ || now - *failed_ >= kPauseAfterFailure)) {
    failed_ = now;
    OpenContext();
  }
  if (!context_ || image.device != context_->device() ||
      !IsReadable(image, size) ||
      (image.finished && !WaitFor(image.finished.get()))) {
    return false;
  }
  if (context_->Read(image, pixels)) {
    return true;
  }
  // Perhaps the card was reset, and then nothing works with the old one. This
  // also makes sure that nobody reads the image any more.
  context_.reset();
  failed_ = now;
  return false;
}

}  // namespace t1000
