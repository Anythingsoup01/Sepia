#include "Sepia/UI/OpenUri.h"

#include <spawn.h>
#include <sys/wait.h>

#include <cctype>
#include <thread>

extern char **environ;

namespace Sepia {

bool OpenUri(const std::string &uri) {
  std::string lower = uri.substr(0, 8);
  for (char &c : lower)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (lower.rfind("http://", 0) != 0 && lower.rfind("https://", 0) != 0 &&
      lower.rfind("mailto:", 0) != 0)
    return false;
  char program[] = "xdg-open";
  std::string address = uri;
  char *argv[] = {program, address.data(), nullptr};
  pid_t pid = 0;
  if (posix_spawnp(&pid, program, nullptr, nullptr, argv, environ) != 0)
    return false;
  // Waited for elsewhere, so it doesn't linger as a zombie.
  std::thread([pid] { waitpid(pid, nullptr, 0); }).detach();
  return true;
}

} // namespace Sepia
