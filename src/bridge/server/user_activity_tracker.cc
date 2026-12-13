#include "src/bridge/server/user_activity_tracker.h"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace moe::bridge::server {

UserActivityTracker::UserActivityTracker(NowProvider now_provider)
    : now_provider(std::move(now_provider)) {}

void UserActivityTracker::record() {
  Clock::time_point const now = now_provider();
  std::scoped_lock const lock(mutex);
  last_activity = now;
}

std::optional<std::chrono::seconds> UserActivityTracker::age() const {
  std::optional<Clock::time_point> recorded;
  {
    std::scoped_lock const lock(mutex);
    recorded = last_activity;
  }
  if (!recorded.has_value()) {
    return std::nullopt;
  }
  Clock::duration const elapsed = now_provider() - *recorded;
  std::chrono::seconds const seconds = std::chrono::duration_cast<std::chrono::seconds>(elapsed);
  return std::max(std::chrono::seconds{0}, seconds);
}

std::string append_user_activity_to_status_json(
    std::string status_json, std::optional<std::chrono::seconds> const last_user_activity_age) {
  if (status_json.empty()) {
    status_json = "{}";
  }
  if (!last_user_activity_age.has_value()) {
    return status_json;
  }
  if (status_json.size() < 2U || status_json.front() != '{' || status_json.back() != '}') {
    return status_json;
  }
  std::int64_t const age_seconds = std::max<std::int64_t>(0, last_user_activity_age->count());
  if (status_json == "{}") {
    return R"({"lastUserActivityAgeSeconds":)" + std::to_string(age_seconds) + "}";
  }
  status_json.pop_back();
  status_json.append(R"(,"lastUserActivityAgeSeconds":)");
  status_json.append(std::to_string(age_seconds));
  status_json.push_back('}');
  return status_json;
}

}  // namespace moe::bridge::server
