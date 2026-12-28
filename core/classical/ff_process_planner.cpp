// SPDX-License-Identifier: GPL-3.0-or-later
#include "classical/ff_process_planner.hpp"

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "protocol.h"

namespace cpor {

namespace {

using Outcome = ClassicalResult::Outcome;

/// Ends a call because of a failed system call.
[[noreturn]] void fail(const std::string& what, int error) {
  throw ClassicalResult{error == ENOMEM ? Outcome::OutOfMemory : Outcome::InternalError,
                        {},
                        what + ": " + std::generic_category().message(error)};
}

/// The task as a message to the helper.
std::vector<std::int32_t> encode(const ClassicalTask& task) {
  if (task.facts < 0) throw ClassicalResult{Outcome::InternalError, {}, "the task has a negative number of facts"};
  constexpr std::size_t kHeaderSize = sizeof(FfTaskHeader) / sizeof(std::int32_t);
  std::vector<std::int32_t> message(kHeaderSize);
  std::vector<bool> listed(static_cast<std::size_t>(task.facts));
  const auto add_list = [&](const std::vector<int>& facts) {
    const std::size_t start = message.size();
    message.push_back(0);
    for (const int fact : facts) {
      if (fact < 0 || fact >= task.facts) {
        throw ClassicalResult{Outcome::InternalError, {}, "the task has no fact " + std::to_string(fact)};
      }
      if (!listed[static_cast<std::size_t>(fact)]) message.push_back(fact);
      listed[static_cast<std::size_t>(fact)] = true;
    }
    for (const int fact : facts) listed[static_cast<std::size_t>(fact)] = false;
    message[start] = static_cast<std::int32_t>(message.size() - start - 1);
  };

  FfTaskHeader header{};
  message.push_back(task.facts);
  add_list(task.initial);
  add_list(task.goal);
  message.push_back(static_cast<std::int32_t>(task.operators.size()));
  for (const ClassicalTask::Operator& op : task.operators) {
    add_list(op.precondition);
    message.push_back(static_cast<std::int32_t>(op.effects.size()));
    header.effects += static_cast<std::int64_t>(op.effects.size());
    for (const ClassicalTask::Effect& effect : op.effects) {
      add_list(effect.condition);
      add_list(effect.add);
      add_list(effect.del);
    }
  }
  header.numbers = static_cast<std::int64_t>(message.size() - kHeaderSize);
  std::memcpy(message.data(), &header, sizeof header);
  return message;
}

struct Descriptor {
  Descriptor() = default;
  ~Descriptor() {
    if (number >= 0) ::close(number);
  }
  Descriptor(const Descriptor&) = delete;
  Descriptor& operator=(const Descriptor&) = delete;

  int number = -1;
};

#ifdef __APPLE__
constexpr int kSendFlags = 0;  // SO_NOSIGPIPE does it
#else
constexpr int kSendFlags = MSG_NOSIGNAL;
#endif

/// A run of the helper. The process ends with this object at the latest.
class Helper {
 public:
  explicit Helper(const std::string& path) {
    // The first end gets the lower number, so the helper's end is never 0, the number that it gets in the helper.
    std::array<int, 2> ends{};
#ifdef __APPLE__
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, ends.data()) != 0) fail("cannot connect to the FF helper", errno);
    for (const int end : ends) ::fcntl(end, F_SETFD, FD_CLOEXEC);
    const int on = 1;
    ::setsockopt(ends[0], SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#else
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends.data()) != 0) {
      fail("cannot connect to the FF helper", errno);
    }
#endif
    Descriptor helper_end;
    socket_.number = ends[0];
    helper_end.number = ends[1];
    ::fcntl(socket_.number, F_SETFL, O_NONBLOCK);
    start(path, helper_end.number);
  }
  Helper(const Helper&) = delete;
  Helper& operator=(const Helper&) = delete;
  ~Helper() {
    if (!running()) return;
    ::kill(pid_, SIGKILL);
    // A waitpid() that blocks can last for ever on macOS, if this process ignores its children and has another one.
    while (running()) pause();
  }

  /// Sends the message and returns everything that the helper sends until it closes its end or dies.
  std::vector<char> exchange(const std::vector<std::int32_t>& message, Deadline& deadline) {
    const char* next = reinterpret_cast<const char*>(message.data());
    const char* const end = next + message.size() * sizeof(std::int32_t);
    std::vector<char> reply;
    while (true) {
      deadline.check();
      // A process that was forked from this one in the meantime can keep the helper's end open.
      const bool ended = !running();
      const int patience = ended ? 0 : static_cast<int>(std::ceil(std::min(deadline.remaining(), 0.05) * 1e3));
      pollfd events{socket_.number, static_cast<short>(next < end ? POLLIN | POLLOUT : POLLIN), 0};
      if (::poll(&events, 1, patience) == 0 && ended) return reply;
      if (events.revents & POLLOUT) {
        next += std::max<ssize_t>(::send(socket_.number, next, static_cast<std::size_t>(end - next), kSendFlags), 0);
      }
      if (events.revents & ~POLLOUT) {
        std::array<char, 4096> buffer;
        const ssize_t count = ::recv(socket_.number, buffer.data(), buffer.size(), 0);
        if (count > 0) reply.insert(reply.end(), buffer.data(), buffer.data() + count);
        if (count == 0 || (count < 0 && errno == ECONNRESET)) return reply;
        if (count < 0 && errno != EAGAIN && errno != EINTR) fail("cannot read the answer of the FF helper", errno);
      }
    }
  }

  /// Waits until the process has ended by itself, normally right after it has closed its end, and returns its status as
  /// waitpid gives it. There is none if this process ignores its children or waits for them elsewhere too.
  std::optional<int> wait(Deadline& deadline) {
    while (running()) {
      deadline.check();
      pause();
    }
    return status_;
  }

 private:
  static void pause() { std::this_thread::sleep_for(std::chrono::microseconds(10)); }

  /// The helper gets its end of the connection as standard input, no standard output, and an empty environment.
  void start(const std::string& path, int helper_end) {
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    ::posix_spawn_file_actions_init(&actions);
    ::posix_spawnattr_init(&attributes);
    short flags = POSIX_SPAWN_SETPGROUP;  // the terminal sends Ctrl-C to our group, and what follows is up to us
    int error = ::posix_spawn_file_actions_adddup2(&actions, helper_end, STDIN_FILENO);
    if (error == 0) error = ::posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
#ifdef __APPLE__
    // Other threads may be between socketpair and fcntl.
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
    if (error == 0) error = ::posix_spawn_file_actions_addinherit_np(&actions, STDERR_FILENO);
#endif
    if (error == 0) error = ::posix_spawnattr_setflags(&attributes, flags);
    std::string name = path;
    std::array<char*, 2> arguments{name.data(), nullptr};
    std::array<char*, 1> environment{nullptr};
    if (error == 0) {
      error = ::posix_spawn(&pid_, path.c_str(), &actions, &attributes, arguments.data(), environment.data());
    }
    ::posix_spawn_file_actions_destroy(&actions);
    ::posix_spawnattr_destroy(&attributes);
    if (error != 0) fail("cannot start " + path, error);
    running_ = true;
  }

  bool running() {
    if (!running_) return false;
    int status = 0;
    const pid_t ended = ::waitpid(pid_, &status, WNOHANG);
    if (ended == pid_) status_ = status;
    running_ = ended == 0;
    return running_;
  }

  Descriptor socket_;
  pid_t pid_ = 0;
  bool running_ = false;
  std::optional<int> status_;
};

ClassicalResult decode(const std::vector<char>& reply, std::optional<int> status) {
  if (status && WIFSIGNALED(*status) && WTERMSIG(*status) == SIGKILL) {
    return {Outcome::OutOfMemory, {}, "the FF helper was killed, as the system does when memory runs out"};
  }
  if (status && WIFSIGNALED(*status)) {
    return {Outcome::InternalError, {}, "signal " + std::to_string(WTERMSIG(*status)) + " ended the FF helper"};
  }
  if (status && WEXITSTATUS(*status) != 0) {
    return {Outcome::InternalError, {}, "the FF helper exited with status " + std::to_string(WEXITSTATUS(*status))};
  }

  FfResultHeader header{};
  if (reply.size() >= sizeof header) std::memcpy(&header, reply.data(), sizeof header);
  if (reply.size() == sizeof header + static_cast<std::size_t>(header.numbers) * sizeof(std::int32_t)) {
    if (header.outcome == FF_PLAN) {
      std::vector<int> plan(static_cast<std::size_t>(header.numbers));
      std::copy(reply.begin() + sizeof header, reply.end(), reinterpret_cast<char*>(plan.data()));
      return {Outcome::Plan, std::move(plan), ""};
    }
    if (header.outcome == FF_EXHAUSTED) {
      return {Outcome::Exhausted, {}, "the search space of the classical task is exhausted"};
    }
    if (header.outcome == FF_OUT_OF_MEMORY) return {Outcome::OutOfMemory, {}, "the FF helper ran out of memory"};
    if (header.outcome == FF_TOO_MANY_EFFECTS) {
      return {Outcome::CutOff, {}, "the classical task has more effects than FF can number"};
    }
  }
  return {Outcome::InternalError,
          {},
          status ? "the FF helper gave no valid answer" : "the FF helper gave no valid answer and left no exit status"};
}

}  // namespace

ClassicalResult FfProcessPlanner::solve(const ClassicalTask& task, Deadline& deadline) {
  try {
    const std::vector<std::int32_t> message = encode(task);
    Helper helper(helper_path_);
    const std::vector<char> reply = helper.exchange(message, deadline);
    return decode(reply, helper.wait(deadline));
  } catch (const ClassicalResult& failure) {
    return failure;
  } catch (const Interrupted& interrupted) {
    return {Outcome::Interrupted, {}, interrupted.what()};
  }
}

}  // namespace cpor
