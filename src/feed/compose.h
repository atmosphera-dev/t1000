// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_FEED_COMPOSE_H_
#define T1000_FEED_COMPOSE_H_

#include <cstdint>
#include <vector>

#include "feed/tab_feed.h"

namespace t1000 {

// Pixels as in Picture, with no space between the rows.
struct Image {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> pixels;
};

// What a person would see: the page, with the open drop-down list drawn over
// it. What sticks out of the page is cut off. |picture| must have a page. An
// empty image if its pixels are lost, see Picture::pixels(). Takes its time, so
// not on the core thread.
Image Compose(const FeedPicture& picture);

}  // namespace t1000

#endif  // T1000_FEED_COMPOSE_H_
