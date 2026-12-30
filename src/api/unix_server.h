// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_UNIX_SERVER_H_
#define T1000_API_UNIX_SERVER_H_

#include <sys/types.h>

#include <filesystem>
#include <memory>
#include <string>

#include <boost/asio/io_context.hpp>

#include "api/connection.h"
#include "core/unique_fd.h"

namespace t1000 {

// A socket that listens at |path|, for its owner only. What is there already is
// replaced. Without a socket, |error| says why.
UniqueFd ListenOnUnixSocket(const std::filesystem::path& path,
                            std::string& error);

// Serves a client of such a socket until it leaves. Refuses it if it is not
// |user|.
std::shared_ptr<ApiConnection> ServeUnixClient(boost::asio::io_context& io,
                                               UniqueFd client,
                                               uid_t user,
                                               ApiHost& host);

}  // namespace t1000

#endif  // T1000_API_UNIX_SERVER_H_
