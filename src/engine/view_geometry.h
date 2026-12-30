// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_VIEW_GEOMETRY_H_
#define T1000_ENGINE_VIEW_GEOMETRY_H_

#include <cstdint>
#include <optional>

namespace t1000 {

// What a page sees as its viewport, in CSS pixels, and how many pixels of a
// picture there are for each of them.
struct ViewSize {
  int width = 0;
  int height = 0;
  double scale = 1;
};

struct PixelSize {
  int width = 0;
  int height = 0;
};

// The largest picture a view may have.
inline constexpr int kMaxPictureSide = 16384;
inline constexpr int64_t kMaxPicturePixels = int64_t{4096} * 4096;

// How many pictures Alloy may have waiting for us in each view. It takes the
// byte budget once, when the view starts, and refuses to grow a view beyond it.
// So the budget is for the largest pictures, whatever the size of the view.
// Alloy only allocates what its pictures really need.
inline constexpr uint32_t kPictureSlots = 4;
inline constexpr uint64_t kPictureBudget =
    kPictureSlots * uint64_t{kMaxPicturePixels} * 4;

// The same for pictures that stay on the graphics card until somebody reads
// them. The feed keeps the newest ones there and others may be reading, so
// there are more. Alloy counts the memory of a picture up to four times, once
// for each part in which the card has it.
inline constexpr uint32_t kCardPictureSlots = 8;
inline constexpr uint64_t kCardPictureBudget =
    kCardPictureSlots * uint64_t{kMaxPicturePixels} * 4 * 4;

// The size of the pictures, or nothing if we do not accept such a view.
std::optional<PixelSize> PixelsOf(const ViewSize& size);

// Alloy keeps the scale as a float, so that is how scales are compared.
bool SameSize(const ViewSize& a, const ViewSize& b);

// Brings a view to the size wanted last. Alloy reports each size that a view
// takes on, and while one report is awaited nothing else is asked for. So a
// report of another size means: ask again.
class ViewGeometry {
 public:
  // A view that starts reports its size without being asked.
  explicit ViewGeometry(const ViewSize& wanted) : wanted_(wanted) {}

  const ViewSize& wanted() const { return wanted_; }

  // Changes what is wanted. True if the caller has to ask Alloy for it. If not,
  // a report is still to come, and Reached() will tell what to do.
  bool Want(const ViewSize& size);

  // Takes a report. True if the view has the wanted size. If not, the caller
  // has to ask for it.
  bool Reached(const ViewSize& reported);

 private:
  ViewSize wanted_;
  bool awaits_report_ = true;
};

}  // namespace t1000

#endif  // T1000_ENGINE_VIEW_GEOMETRY_H_
