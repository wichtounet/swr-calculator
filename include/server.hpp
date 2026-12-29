//=======================================================================
// Copyright Baptiste Wicht 2019-2024.
// Distributed under the MIT License.
// (See accompanying file LICENSE or copy at
//  http://opensource.org/licenses/MIT)
//=======================================================================

#pragma once

#include <string>
#include <vector>

namespace httplib {
class Server;
} // namespace httplib

namespace swr {

// Register all the API endpoints on the given server
void register_api(httplib::Server& server);

int server(const std::vector<std::string>& args);

} // namespace swr
