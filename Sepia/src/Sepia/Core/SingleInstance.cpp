#include "Sepia/Core/SingleInstance.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace Sepia::SingleInstance {

// How long a new copy waits for the running one to answer. It may be busy
// (a file dialog open); then a second copy starts instead.
static constexpr int AnswerMs = 1500;
// The most one request may be, and all of them together.
static constexpr size_t MaxRequests = 64 * 1024;

// $XDG_RUNTIME_DIR/Sepia.sock: a folder only this user can use.
// Without one, nothing is shared (each copy runs alone). In a Flatpak,
// each copy has a runtime folder of its own, and only
// $XDG_RUNTIME_DIR/app/<the app's ID> is shared between them.
static std::string SocketPath() {
  const char *runtime = std::getenv("XDG_RUNTIME_DIR");
  if (!runtime || !*runtime)
    return {};
  struct stat info {};
  if (stat(runtime, &info) != 0 || info.st_uid != getuid() ||
      (info.st_mode & 077) != 0)
    return {};
  std::string folder = runtime;
  if (const char *flatpak = std::getenv("FLATPAK_ID");
      flatpak && *flatpak && !std::strchr(flatpak, '/')) {
    folder += std::string("/app/") + flatpak;
    if (stat(folder.c_str(), &info) != 0 || !S_ISDIR(info.st_mode))
      return {};
  }
  std::string path = folder + "/Sepia.sock";
  if (path.size() >= sizeof(sockaddr_un::sun_path))
    return {};
  return path;
}

static int Connect(const std::string &path) {
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0)
    return -1;
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  std::strncpy(address.sun_path, path.c_str(), sizeof(address.sun_path) - 1);
  if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
    close(fd);
    return -1;
  }
  return fd;
}

// Waits up to ms for fd to be readable.
static bool WaitReadable(int fd, int ms) {
  pollfd p{fd, POLLIN, 0};
  int result;
  do
    result = poll(&p, 1, ms);
  while (result < 0 && errno == EINTR);
  return result > 0;
}

bool Forward(const std::vector<std::string> &requests) {
  const std::string path = SocketPath();
  if (path.empty())
    return false;
  int fd = Connect(path);
  if (fd < 0)
    return false;
  std::string message;
  for (const std::string &request : requests)
    message += request + "\n";
  bool sent = true;
  for (size_t done = 0; done < message.size() && sent;) {
    ssize_t n = send(fd, message.data() + done, message.size() - done,
                     MSG_NOSIGNAL);
    if (n < 0 && errno == EINTR)
      continue;
    sent = n > 0;
    done += n > 0 ? static_cast<size_t>(n) : 0;
  }
  shutdown(fd, SHUT_WR);
  // It says "ok" once it has them.
  char answer[8] = {};
  bool ok = false;
  if (sent && WaitReadable(fd, AnswerMs))
    ok = recv(fd, answer, sizeof(answer) - 1, 0) >= 2 &&
         std::strncmp(answer, "ok", 2) == 0;
  close(fd);
  return ok;
}

Server::~Server() {
  m_Stop = true;
  if (m_Watcher.joinable())
    m_Watcher.join();
  if (m_Socket < 0)
    return;
  close(m_Socket);
  unlink(m_Path.c_str());
}

void Server::Watch() {
  while (!m_Stop) {
    pollfd p{m_Socket, POLLIN, 0};
    // Woken now and then to see whether to stop.
    if (poll(&p, 1, 250) > 0 && (p.revents & POLLIN)) {
      m_Arrived();
      // Taken on the frame that asks: not asked again until then.
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
  }
}

bool Server::Start(std::function<void()> arrived) {
  m_Path = SocketPath();
  if (m_Path.empty() || m_Socket >= 0)
    return false;
  // Another copy answering: it keeps the socket.
  if (int other = Connect(m_Path); other >= 0) {
    close(other);
    return false;
  }
  // Left by a copy that ended without cleaning up.
  unlink(m_Path.c_str());
  m_Socket = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (m_Socket < 0)
    return false;
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  std::strncpy(address.sun_path, m_Path.c_str(), sizeof(address.sun_path) - 1);
  if (bind(m_Socket, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 ||
      listen(m_Socket, 8) != 0) {
    close(m_Socket);
    m_Socket = -1;
    return false;
  }
  chmod(m_Path.c_str(), 0600);
  if (arrived) {
    m_Arrived = std::move(arrived);
    m_Watcher = std::thread(&Server::Watch, this);
  }
  return true;
}

std::vector<std::string> Server::Poll() {
  std::vector<std::string> requests;
  if (m_Socket < 0)
    return requests;
  while (true) {
    int client = accept4(m_Socket, nullptr, nullptr, SOCK_CLOEXEC);
    if (client < 0)
      break; // None waiting (or an error): try again next frame
    // Only this user's programs may ask.
    ucred peer{};
    socklen_t length = sizeof(peer);
    if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &length) != 0 ||
        peer.uid != getuid()) {
      close(client);
      continue;
    }
    // The new copy sends everything at once, then stops sending.
    std::string message;
    char buffer[4096];
    const auto start = std::chrono::steady_clock::now();
    while (message.size() < MaxRequests &&
           std::chrono::steady_clock::now() - start <
               std::chrono::milliseconds(500)) {
      if (!WaitReadable(client, 100))
        continue;
      ssize_t n = recv(client, buffer, sizeof(buffer), 0);
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        break;
      message.append(buffer, static_cast<size_t>(n));
    }
    send(client, "ok\n", 3, MSG_NOSIGNAL);
    close(client);
    size_t begin = 0;
    while (begin < message.size()) {
      size_t end = message.find('\n', begin);
      if (end == std::string::npos)
        end = message.size();
      if (end > begin)
        requests.push_back(message.substr(begin, end - begin));
      begin = end + 1;
    }
  }
  return requests;
}

} // namespace Sepia::SingleInstance
