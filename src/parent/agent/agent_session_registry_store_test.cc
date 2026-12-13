#include "src/parent/agent/agent_session_registry_store.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <stdexcept>

#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

PaneId pane(PaneId::Value const value) {
  std::optional<PaneId> const id = PaneId::from_value(value);
  if (!id.has_value()) {
    throw std::invalid_argument("invalid pane id");
  }
  return *id;
}

TEST(AgentSessionRegistryStoreTest, ReturnsEmptyWhenFileDoesNotExist) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-store-empty";
  AgentSessionRegistryStore const store(temp_dir / "agent_sessions.pb");
  AgentSessionRegistry const loaded = store.load();
  EXPECT_TRUE(loaded.ordered_active_sessions().empty());
  EXPECT_TRUE(loaded.ordered_archived_sessions().empty());
}

TEST(AgentSessionRegistryStoreTest, RoundTripsAllThreeProvidersPrioritiesAndReasons) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-store-roundtrip";
  AgentSessionRegistryStore const store(temp_dir / "nested" / "agent_sessions.pb");

  AgentSessionRegistry registry;
  registry.add(
      AgentSessionRegistration{
          .id = AgentSessionId("s-codex"),
          .provider = AgentProvider::CODEX,
          .provider_session_id = ProviderSessionId("codex-thread-1"),
          .location =
              AgentSessionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "tray 1",
                  .workspace_path = std::filesystem::path("/repo/one"),
                  .pane_id = pane(1),
              },
      },
      AgentSessionTimestamp(100));
  registry.add(
      AgentSessionRegistration{
          .id = AgentSessionId("s-claude"),
          .provider = AgentProvider::CLAUDE_CODE,
          .provider_session_id = ProviderSessionId("claude-session-2"),
          .location =
              AgentSessionLocation{
                  .tray_key = "worktree:/repo/two",
                  .tray_label = "two",
                  .workspace_path = std::filesystem::path("/repo/two"),
                  .pane_id = pane(2),
              },
      },
      AgentSessionTimestamp(200));
  registry.add(
      AgentSessionRegistration{
          .id = AgentSessionId("s-agy"),
          .provider = AgentProvider::ANTIGRAVITY,
          .provider_session_id = ProviderSessionId("agy-conv-3"),
          .location =
              AgentSessionLocation{
                  .tray_key = "worktree:/repo/three",
                  .tray_label = "three",
                  .workspace_path = std::filesystem::path("/repo/three"),
                  .pane_id = pane(3),
              },
          .spawned_by = std::string("Agy @ master"),
          .ledger_item_id = std::string("ldg-9"),
          .spawn_depth = 1U,
      },
      AgentSessionTimestamp(300));

  EXPECT_TRUE(registry.input_required(AgentSessionId("s-codex"), AgentNeedsActionReason::PERMISSION,
                                      AgentSessionTimestamp(400)));
  EXPECT_TRUE(registry.update_prompt_snippet(AgentSessionId("s-agy"), "Fix failing bazel test"));
  EXPECT_TRUE(registry.toggle_priority(AgentSessionId("s-agy")));
  EXPECT_TRUE(registry.toggle_priority(AgentSessionId("s-codex")));
  EXPECT_TRUE(registry.archive(AgentSessionId("s-claude"), AgentArchiveReason::EXPLICIT,
                               AgentSessionTimestamp(500)));
  EXPECT_TRUE(registry.mark_resume_failure(AgentSessionId("s-claude"),
                                           AgentResumeFailureReason::PROVIDER_HISTORY_UNAVAILABLE));

  store.save(registry);
  AgentSessionRegistry const reloaded = store.load();

  EXPECT_EQ(reloaded.priority_rank(AgentSessionId("s-agy")), 1U);
  EXPECT_EQ(reloaded.priority_rank(AgentSessionId("s-codex")), 2U);

  AgentSession const* const agy = reloaded.find(AgentSessionId("s-agy"));
  ASSERT_NE(agy, nullptr);
  EXPECT_EQ(agy->provider, AgentProvider::ANTIGRAVITY);
  EXPECT_EQ(agy->provider_session_id, ProviderSessionId("agy-conv-3"));
  EXPECT_EQ(agy->prompt_snippet, "Fix failing bazel test");
  EXPECT_EQ(agy->spawned_by, std::optional<std::string>("Agy @ master"));
  EXPECT_EQ(agy->ledger_item_id, std::optional<std::string>("ldg-9"));
  EXPECT_EQ(agy->spawn_depth, 1U);

  AgentSession const* const claude = reloaded.find(AgentSessionId("s-claude"));
  ASSERT_NE(claude, nullptr);
  EXPECT_EQ(claude->state, AgentSessionState::ARCHIVED);
  EXPECT_EQ(claude->archive_reason, AgentArchiveReason::EXPLICIT);
  EXPECT_EQ(claude->resume_failure_reason, AgentResumeFailureReason::PROVIDER_HISTORY_UNAVAILABLE);
}

TEST(AgentSessionRegistryStoreTest, RejectsCorruptProtobufPayload) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-store-corrupt";
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const path = temp_dir / "agent_sessions.pb";
  std::ofstream out(path, std::ios::binary);
  out << "not-valid-protobuf";
  out.close();

  AgentSessionRegistryStore const store(path);
  EXPECT_THROW((void)store.load(), std::invalid_argument);
}

}  // namespace
}  // namespace moe::parent
