#pragma once

#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace moe::bridge::server {

class UserActivityTracker {
 public:
  using Clock = std::chrono::steady_clock;
  using NowProvider = std::function<Clock::time_point()>;

  explicit UserActivityTracker(NowProvider now_provider = &Clock::now);

  UserActivityTracker(UserActivityTracker const&) = delete;
  UserActivityTracker& operator=(UserActivityTracker const&) = delete;

  void record();
  [[nodiscard]] std::optional<std::chrono::seconds> age() const;

 private:
  NowProvider now_provider;
  mutable std::mutex mutex;
  std::optional<Clock::time_point> last_activity;
};

[[nodiscard]] std::string append_user_activity_to_status_json(
    std::string status_json, std::optional<std::chrono::seconds> last_user_activity_age);

}  // namespace moe::bridge::server
