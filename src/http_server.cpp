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

#include "http_server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <mutex>
#include <sstream>
#include <stdexcept>

namespace dcw {

HttpResponse HttpResponse::text(const std::string& s, int status) {
    HttpResponse r;
    r.status = status;
    r.body = s;
    return r;
}
HttpResponse HttpResponse::json(const std::string& s, int status) {
    HttpResponse r;
    r.status = status;
    r.content_type = "application/json; charset=utf-8";
    r.body = s;
    return r;
}
HttpResponse HttpResponse::not_found() { return text("not found\n", 404); }

namespace {

std::string url_decode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int a = hex(s[i + 1]), b = hex(s[i + 2]);
            if (a >= 0 && b >= 0) {
                o += char(a * 16 + b);
                i += 2;
                continue;
            }
        }
        o += s[i] == '+' ? ' ' : s[i];
    }
    return o;
}

const char* reason(int s) {
    switch (s) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 500: return "Internal Server Error";
    }
    return "OK";
}

bool send_all(int fd, const char* data, size_t n) {
    while (n > 0) {
        ssize_t w = ::send(fd, data, n, MSG_NOSIGNAL);
        if (w < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        data += w;
        n -= size_t(w);
    }
    return true;
}

}  // namespace

struct HttpServer::Impl {
    std::map<std::string, Handler> routes;
    std::map<std::string, SseProducer> sse;
    int listen_fd = -1;
    int port = 0;
    std::atomic<bool> running{false};
    std::thread acceptor;
    std::mutex clients_mu;
    std::vector<std::thread> clients;
    std::vector<int> client_fds;

    void handle(int fd) {
        timeval tv{10, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        std::string req;
        char buf[4096];
        while (req.find("\r\n\r\n") == std::string::npos && req.size() < 16384) {
            ssize_t n = ::recv(fd, buf, sizeof buf, 0);
            if (n <= 0) return;
            req.append(buf, size_t(n));
        }
        std::istringstream in(req);
        HttpRequest r;
        std::string target, version;
        in >> r.method >> target >> version;
        if (r.method.empty() || target.empty()) return;
        auto q = target.find('?');
        r.path = url_decode(target.substr(0, q));
        if (q != std::string::npos) {
            r.query = target.substr(q + 1);
            std::istringstream qs(r.query);
            std::string kv;
            while (std::getline(qs, kv, '&')) {
                auto e = kv.find('=');
                if (e == std::string::npos) r.params[url_decode(kv)] = "";
                else r.params[url_decode(kv.substr(0, e))] = url_decode(kv.substr(e + 1));
            }
        }

        auto sit = sse.find(r.path);
        if (sit != sse.end() && r.method == "GET") {
            std::string hdr = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\n"
                              "Connection: keep-alive\r\nX-Accel-Buffering: no\r\n\r\n: connected\n\n";
            if (!send_all(fd, hdr.data(), hdr.size())) return;
            uint64_t cursor = 0;
            int idle_ticks = 0;
            while (running) {
                std::string out;
                bool cont = sit->second(cursor, out);
                if (!out.empty()) {
                    if (!send_all(fd, out.data(), out.size())) return;
                    idle_ticks = 0;
                } else if (++idle_ticks >= 150) {  // keep-alive comment every ~15 s
                    if (!send_all(fd, ": ping\n\n", 8)) return;
                    idle_ticks = 0;
                }
                if (!cont) return;
                pollfd p{fd, POLLIN, 0};
                int pr = ::poll(&p, 1, 100);
                if (pr > 0 && (p.revents & (POLLHUP | POLLERR))) return;
                if (pr > 0 && (p.revents & POLLIN)) {
                    char tmp[256];
                    ssize_t n = ::recv(fd, tmp, sizeof tmp, MSG_DONTWAIT);
                    if (n == 0) return;
                }
            }
            return;
        }

        HttpResponse resp;
        if (r.method != "GET" && r.method != "HEAD") {
            resp = HttpResponse::text("method not allowed\n", 405);
        } else {
            auto it = routes.find(r.path);
            if (it == routes.end()) resp = HttpResponse::not_found();
            else {
                try {
                    resp = it->second(r);
                } catch (const std::exception& e) {
                    resp = HttpResponse::text(std::string("error: ") + e.what() + "\n", 500);
                }
            }
        }
        std::ostringstream out;
        out << "HTTP/1.1 " << resp.status << ' ' << reason(resp.status) << "\r\n"
            << "Content-Type: " << resp.content_type << "\r\n"
            << "Content-Length: " << resp.body.size() << "\r\n"
            << "Cache-Control: no-store\r\n"
            << "Connection: close\r\n";
        for (auto& [k, v] : resp.headers) out << k << ": " << v << "\r\n";
        out << "\r\n";
        if (r.method != "HEAD") out << resp.body;
        std::string s = out.str();
        send_all(fd, s.data(), s.size());
    }

    void accept_loop() {
        while (running) {
            pollfd p{listen_fd, POLLIN, 0};
            int pr = ::poll(&p, 1, 200);
            if (pr <= 0) continue;
            int fd = ::accept(listen_fd, nullptr, nullptr);
            if (fd < 0) continue;
            int one = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            std::lock_guard<std::mutex> lk(clients_mu);
            client_fds.push_back(fd);
            clients.emplace_back([this, fd] {
                handle(fd);
                ::shutdown(fd, SHUT_RDWR);
                ::close(fd);
            });
        }
    }
};

HttpServer::HttpServer() : impl_(std::make_unique<Impl>()) {}
HttpServer::~HttpServer() { stop(); }

void HttpServer::route(const std::string& path, Handler h) { impl_->routes[path] = std::move(h); }
void HttpServer::sse_route(const std::string& path, SseProducer p) { impl_->sse[path] = std::move(p); }
int HttpServer::port() const { return impl_->port; }

void HttpServer::start(const std::string& bind_addr, int port) {
    Impl& m = *impl_;
    std::signal(SIGPIPE, SIG_IGN);
    m.listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (m.listen_fd < 0) throw std::runtime_error("socket() failed");
    int one = 1;
    setsockopt(m.listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(uint16_t(port));
    if (bind_addr.empty() || bind_addr == "0.0.0.0") addr.sin_addr.s_addr = INADDR_ANY;
    else if (inet_pton(AF_INET, bind_addr.c_str(), &addr.sin_addr) != 1)
        throw std::runtime_error("bad bind address " + bind_addr);
    if (::bind(m.listen_fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) < 0) {
        std::string e = std::strerror(errno);
        ::close(m.listen_fd);
        m.listen_fd = -1;
        throw std::runtime_error("cannot bind port " + std::to_string(port) + ": " + e);
    }
    if (::listen(m.listen_fd, 16) < 0) throw std::runtime_error("listen() failed");
    sockaddr_in got{};
    socklen_t gl = sizeof got;
    getsockname(m.listen_fd, reinterpret_cast<sockaddr*>(&got), &gl);
    m.port = ntohs(got.sin_port);
    m.running = true;
    m.acceptor = std::thread([&m] { m.accept_loop(); });
}

void HttpServer::stop() {
    Impl& m = *impl_;
    if (!m.running.exchange(false)) return;
    if (m.acceptor.joinable()) m.acceptor.join();
    if (m.listen_fd >= 0) ::close(m.listen_fd);
    m.listen_fd = -1;
    std::lock_guard<std::mutex> lk(m.clients_mu);
    for (int fd : m.client_fds) ::shutdown(fd, SHUT_RDWR);
    for (auto& t : m.clients)
        if (t.joinable()) t.join();
    m.clients.clear();
    m.client_fds.clear();
}

}  // namespace dcw
