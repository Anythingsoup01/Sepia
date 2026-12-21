#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

// One app for all documents: opening a file while the app is running opens
// it in a tab there, rather than starting another copy. The running copy
// listens on a socket in the user's runtime folder; a new one hands it what
// it was asked to do, and goes.
//
// Requests are lines of text: "open <absolute path>", "new" (the template
// gallery), or "activate" (just come forward).
namespace DocumentViewer::SingleInstance {

// Gives the requests to a running copy. True if it took them, so this one
// can go; false if there's none (or it didn't answer in time).
bool Forward(const std::vector<std::string> &requests);

// The running copy's side.
class Server {
public:
  Server() = default;
  ~Server();
  Server(const Server &) = delete;
  Server &operator=(const Server &) = delete;

  // Starts listening, unless another copy already is (then false).
  // arrived is called, on a thread of the server's own, when a copy is
  // waiting to hand over requests: Poll takes them.
  bool Start(std::function<void()> arrived = {});
  // Requests that have arrived since the last call. Never waits.
  std::vector<std::string> Poll();

private:
  void Watch();

  int m_Socket = -1;
  std::string m_Path;
  std::function<void()> m_Arrived;
  std::atomic<bool> m_Stop = false;
  std::thread m_Watcher;
};

} // namespace DocumentViewer::SingleInstance
