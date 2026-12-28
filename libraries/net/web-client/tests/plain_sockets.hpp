// What web-client's tests need of the system itself, below vtr: a server that takes none of
// vtr's memory, a port that never answers, and a process that can open no more sockets.
// web_client_plain_sockets_linux.cpp and web_client_plain_sockets_windows.cpp hold each system's
// calls. Everything listens on the loopback interface.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace fixture {

using native_socket = std::intptr_t; // a descriptor, or Windows' SOCKET; -1 for none

// A listener on a free port of 127.0.0.1.
native_socket listen_on_loopback(std::uint16_t* out_port);
// The next connection, or -1 when the listener ends.
native_socket take(native_socket door);
// Reads once. Whether something came.
bool hear(native_socket client);
// Sends `said` and closes the connection.
void end_with(native_socket client, std::string_view said);
// Ends the listener and waits for the thread that takes from it.
void stop(native_socket door, std::thread& taking);

// A server on a thread of its own: it answers what comes with "hello".
class plain_server {
public:
  plain_server() {
    std::uint16_t port = 0;
    door_ = listen_on_loopback(&port);
    address = "http://127.0.0.1:" + std::to_string(port) + "/";
    thread_ = std::thread([this] {
      constexpr std::string_view hello =
          "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello";
      for (native_socket client = 0; (client = take(door_)) != -1;) {
        const bool came = hear(client);
        heard += came ? 1 : 0;
        while (came && thinks)
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        end_with(client, came ? hello : "");
      }
    });
  }
  ~plain_server() { stop(door_, thread_); }
  plain_server(const plain_server&) = delete;
  plain_server& operator=(const plain_server&) = delete;
  std::string address;
  std::atomic<int> heard = 0;       // requests, each before it is answered
  std::atomic<bool> thinks = false; // for as long as this is so it answers nobody

private:
  native_socket door_ = -1;
  std::thread thread_;
};

// A port of ::1 where a connection is neither made nor refused.
class silent_door {
public:
  silent_door();
  ~silent_door();
  silent_door(const silent_door&) = delete;
  silent_door& operator=(const silent_door&) = delete;
  std::uint16_t port = 0;

private:
  std::vector<native_socket> held_;
};

// Until it goes, this process can open no socket: every descriptor is taken, or on Windows,
// which has no such limit, each new one is refused as if there were.
class all_descriptors {
public:
  all_descriptors();
  ~all_descriptors();
  all_descriptors(const all_descriptors&) = delete;
  all_descriptors& operator=(const all_descriptors&) = delete;

private:
  std::uint64_t limit_before_ = 0;
  std::vector<native_socket> taken_;
};

} // namespace fixture
