// DoomsdayCW - offline CW (Morse) appliance for ham radio.
// Copyright (C) 2026 Jeff Steinport
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License, version 3, as
// published by the Free Software Foundation.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#pragma once
// Minimal embedded HTTP/1.1 server (plain sockets, no TLS, meant for the
// local network). Serves the web UI and a Server-Sent Events stream.
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace dcw {

struct HttpRequest {
    std::string method;
    std::string path;    ///< without query string
    std::string query;   ///< without '?'
    std::map<std::string, std::string> params;  ///< parsed query parameters
};

struct HttpResponse {
    int status = 200;
    std::string content_type = "text/plain; charset=utf-8";
    std::string body;
    std::map<std::string, std::string> headers;

    static HttpResponse text(const std::string& s, int status = 200);
    static HttpResponse json(const std::string& s, int status = 200);
    static HttpResponse not_found();
};

class HttpServer {
public:
    using Handler = std::function<HttpResponse(const HttpRequest&)>;
    /// Produces the next SSE payload(s) for one client. The cursor is client
    /// state, starting at 0. Return false to close the stream.
    using SseProducer = std::function<bool(uint64_t& cursor, std::string& out)>;

    HttpServer();
    ~HttpServer();

    void route(const std::string& path, Handler h);
    void sse_route(const std::string& path, SseProducer p);

    /// Bind and start serving in background threads. Throws on failure.
    void start(const std::string& bind_addr, int port);
    void stop();
    int port() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dcw
