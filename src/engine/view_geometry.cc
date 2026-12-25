// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/view_geometry.h"

#include <cmath>
#include <utility>

namespace t1000 {
namespace {

// As Alloy computes it.
double ScaledUp(int length, double scale) {
  return std::ceil(static_cast<float>(length) * static_cast<float>(scale));
}

}  // namespace

std::optional<PixelSize> PixelsOf(const ViewSize& size) {
  if (size.width <= 0 || size.height <= 0 || !std::isfinite(size.scale) ||
      size.scale <= 0) {
    return std::nullopt;
  }
  const double width = ScaledUp(size.width, size.scale);
  const double height = ScaledUp(size.height, size.scale);
  // A tiny scale may become 0 as a float.
  if (width < 1 || height < 1 || width > kMaxPictureSide ||
      height > kMaxPictureSide || width * height > kMaxPicturePixels) {
    return std::nullopt;
  }
  return PixelSize{static_cast<int>(width), static_cast<int>(height)};
}

bool SameSize(const ViewSize& a, const ViewSize& b) {
  return a.width == b.width && a.height == b.height &&
         static_cast<float>(a.scale) == static_cast<float>(b.scale);
}

bool ViewGeometry::Want(const ViewSize& size) {
  wanted_ = size;
  return !std::exchange(awaits_report_, true);
}

bool ViewGeometry::Reached(const ViewSize& reported) {
  const bool reached = SameSize(reported, wanted_);
  awaits_report_ = !reached;
  return reached;
}

}  // namespace t1000
