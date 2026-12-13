#include "src/bridge/server/user_activity_tracker.h"

#include <chrono>
#include <optional>
#include <string>

#include "gtest/gtest.h"

namespace {

using namespace std::chrono_literals;
using moe::bridge::server::append_user_activity_to_status_json;
using moe::bridge::server::UserActivityTracker;

TEST(UserActivityTrackerTest, ReturnsEmptyBeforeFirstActivityAndTracksElapsedSeconds) {
  UserActivityTracker::Clock::time_point current = UserActivityTracker::Clock::time_point{100s};
  UserActivityTracker tracker([&current] { return current; });

  EXPECT_FALSE(tracker.age().has_value());

  tracker.record();
  EXPECT_EQ(tracker.age(), 0s);

  current += 42s + 900ms;
  EXPECT_EQ(tracker.age(), 42s);

  current += 257s + 100ms;
  EXPECT_EQ(tracker.age(), 300s);

  tracker.record();
  EXPECT_EQ(tracker.age(), 0s);
}

TEST(UserActivityTrackerTest, ClampsNegativeElapsedDurationToZero) {
  UserActivityTracker::Clock::time_point current = UserActivityTracker::Clock::time_point{100s};
  UserActivityTracker tracker([&current] { return current; });

  tracker.record();
  current -= 5s;
  EXPECT_EQ(tracker.age(), 0s);
}

TEST(UserActivityTrackerTest, AppendsActivityAgeToStatusJson) {
  EXPECT_EQ(append_user_activity_to_status_json("", std::nullopt), "{}");
  EXPECT_EQ(append_user_activity_to_status_json("", 15s), R"({"lastUserActivityAgeSeconds":15})");
  EXPECT_EQ(append_user_activity_to_status_json(R"({"trayKey":"anonymous:1"})", std::nullopt),
            R"({"trayKey":"anonymous:1"})");
  EXPECT_EQ(append_user_activity_to_status_json(R"({"trayKey":"anonymous:1"})", 299s),
            R"({"trayKey":"anonymous:1","lastUserActivityAgeSeconds":299})");
  EXPECT_EQ(append_user_activity_to_status_json(R"({"trayKey":"anonymous:1"})", -3s),
            R"({"trayKey":"anonymous:1","lastUserActivityAgeSeconds":0})");
}

}  // namespace
