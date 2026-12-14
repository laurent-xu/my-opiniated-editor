#include "src/parent/ledger/ledger_manager.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

std::filesystem::path unique_test_dir(std::string const& name) {
  std::filesystem::path const root =
      test_support::required_environment_path("TEST_TMPDIR") / ("ledger_manager_" + name);
  std::filesystem::remove_all(root);
  return root;
}

LedgerPriorityScore must_score(int const value) {
  std::optional<LedgerPriorityScore> const parsed = LedgerPriorityScore::from_int(value);
  if (!parsed.has_value()) {
    throw std::invalid_argument("unexpected invalid test priority score");
  }
  return *parsed;
}

TEST(LedgerManagerTest, AddUpdateDispatchAndStatusLifecycle) {
  std::filesystem::path const dir = unique_test_dir("lifecycle");
  LedgerManager manager = LedgerManager::load_or_recover(dir);

  LedgerMutationResult const added = manager.add(
      LedgerAddRequest{
          .title = "  Support   background\ntrays  ",
          .details = "  Allow agents to spawn worktrees without stealing focus.  ",
          .repository_root = "",
          .suggested_branch = "",
          .tags = {"agents", "trays", "agents", "  "},
          .created_by = "codex",
          .priority_scores = {},
      },
      1000);
  ASSERT_TRUE(added.ok);
  if (!added.item.has_value()) {
    FAIL() << "expected added ledger item";
    return;
  }
  EXPECT_EQ(added.item->id, LedgerItemId("ldg-1"));
  EXPECT_EQ(added.item->title, "Support background trays");
  EXPECT_EQ(added.item->details, "Allow agents to spawn worktrees without stealing focus.");
  EXPECT_EQ(added.item->tags, (std::vector<std::string>{"agents", "trays"}));
  EXPECT_EQ(added.item->created_by, "codex");
  EXPECT_EQ(added.item->status, LedgerItemStatus::OPEN);
  EXPECT_EQ(suggest_ledger_branch_name(*added.item), "feat/support-background-trays");

  std::string const prompt = build_ledger_dispatch_prompt(*added.item);
  EXPECT_NE(prompt.find("ldg-1"), std::string::npos);
  EXPECT_NE(prompt.find("Support background trays"), std::string::npos);
  EXPECT_NE(prompt.find("moe ledger done ldg-1"), std::string::npos);

  LedgerMutationResult const dispatched = manager.record_dispatch(
      LedgerDispatchRecord{
          .id = added.item->id,
          .mode = LedgerDispatchMode::SINGLE_AGENT,
          .provider = "antigravity",
          .tray_key = "worktree:/repo/bg-trays",
          .session_id = "agent-4",
          .discussion_id = std::nullopt,
      },
      2000);
  ASSERT_TRUE(dispatched.ok);
  if (!dispatched.item.has_value()) {
    FAIL() << "expected dispatched ledger item";
    return;
  }
  EXPECT_EQ(dispatched.item->status, LedgerItemStatus::IN_PROGRESS);
  EXPECT_EQ(dispatched.item->linked_tray_key,
            std::optional<std::string>("worktree:/repo/bg-trays"));
  EXPECT_EQ(dispatched.item->linked_session_id, std::optional<std::string>("agent-4"));

  LedgerMutationResult const done =
      manager.set_status(added.item->id, LedgerItemStatus::DONE, 3000);
  ASSERT_TRUE(done.ok);
  if (!done.item.has_value()) {
    FAIL() << "expected done ledger item";
    return;
  }
  EXPECT_EQ(done.item->status, LedgerItemStatus::DONE);
  EXPECT_EQ(manager.counts(), (LedgerCounts{.open = 0U, .in_progress = 0U, .done = 1U}));
}

TEST(LedgerManagerTest, ExternalWritesMergeWithoutLostUpdates) {
  std::filesystem::path const dir = unique_test_dir("concurrent");
  LedgerManager parent_mgr = LedgerManager::load_or_recover(dir);
  LedgerManager cli_mgr = LedgerManager::load_or_recover(dir);

  LedgerMutationResult const first = parent_mgr.add(
      LedgerAddRequest{
          .title = "First idea",
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "user",
          .priority_scores = {},
      },
      100);
  ASSERT_TRUE(first.ok);

  // cli_mgr did not explicitly call reload_if_changed before adding; it must still preserve first.
  LedgerMutationResult const second = cli_mgr.add(
      LedgerAddRequest{
          .title = "Second idea from agy",
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "agy",
          .priority_scores = {},
      },
      200);
  ASSERT_TRUE(second.ok);
  if (!second.item.has_value()) {
    FAIL() << "expected second ledger item";
    return;
  }
  EXPECT_EQ(second.item->id, LedgerItemId("ldg-2"));

  EXPECT_TRUE(parent_mgr.reload_if_changed());
  EXPECT_EQ(parent_mgr.items().size(), 2U);
  EXPECT_NE(parent_mgr.find(LedgerItemId("ldg-1")), nullptr);
  EXPECT_NE(parent_mgr.find(LedgerItemId("ldg-2")), nullptr);
}

TEST(LedgerManagerTest, RecoverFromCorruptStoreFile) {
  std::filesystem::path const dir = unique_test_dir("recover");
  std::filesystem::create_directories(dir);
  std::ofstream out(dir / "ledger.pb", std::ios::binary);
  out << "corrupt";
  out.close();

  LedgerManager manager = LedgerManager::load_or_recover(dir);
  EXPECT_TRUE(manager.items().empty());
  EXPECT_TRUE(manager.notice().has_value());
  EXPECT_TRUE(std::filesystem::exists(dir / "ledger.pb.corrupt"));
}

TEST(LedgerManagerTest, RejectsEmptyTitleAndHandlesSuggestedBranch) {
  std::filesystem::path const dir = unique_test_dir("validation");
  LedgerManager manager = LedgerManager::load_or_recover(dir);

  LedgerMutationResult const empty = manager.add(
      LedgerAddRequest{
          .title = "   \n\t  ",
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = {},
          .priority_scores = {},
      },
      100);
  EXPECT_FALSE(empty.ok);
  EXPECT_TRUE(empty.error.has_value());

  LedgerMutationResult const with_branch = manager.add(
      LedgerAddRequest{
          .title = "Custom branch test",
          .details = {},
          .repository_root = {},
          .suggested_branch = "fix/my-custom-branch",
          .tags = {},
          .created_by = {},
          .priority_scores = {},
      },
      200);
  ASSERT_TRUE(with_branch.ok);
  if (!with_branch.item.has_value()) {
    FAIL() << "expected ledger item with branch";
    return;
  }
  EXPECT_EQ(suggest_ledger_branch_name(*with_branch.item), "fix/my-custom-branch");

  std::optional<std::string> const json =
      serialize_ledger_snapshot_json(manager.revision(), manager.counts(), manager.items());
  if (!json.has_value()) {
    FAIL() << "expected ledger snapshot JSON";
    return;
  }
  EXPECT_NE(json->find("ledgerSnapshot"), std::string::npos);
  EXPECT_NE(json->find("fix/my-custom-branch"), std::string::npos);
}

TEST(LedgerManagerTest, SupportsLongTitlesUpTo2400BytesWithUtf8SafeTruncation) {
  std::filesystem::path const dir = unique_test_dir("long_title");
  LedgerManager manager = LedgerManager::load_or_recover(dir);

  std::string const within_limit(2000U, 'x');
  LedgerMutationResult const kept = manager.add(
      LedgerAddRequest{
          .title = within_limit,
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "user",
          .priority_scores = {},
      },
      100);
  ASSERT_TRUE(kept.ok);
  if (!kept.item.has_value()) {
    FAIL() << "expected ledger item with 2000-byte title";
    return;
  }
  EXPECT_EQ(kept.item->title.size(), 2000U);
  EXPECT_EQ(kept.item->title, within_limit);

  std::string straddling(2399U, 'a');
  straddling.append("\xC3\xA9");  // 2-byte UTF-8 sequence straddling byte 2400.
  straddling.append("tail");
  LedgerMutationResult const truncated = manager.add(
      LedgerAddRequest{
          .title = straddling,
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "user",
          .priority_scores = {},
      },
      200);
  ASSERT_TRUE(truncated.ok);
  if (!truncated.item.has_value()) {
    FAIL() << "expected truncated ledger item";
    return;
  }
  EXPECT_EQ(truncated.item->title.size(), 2399U);
  EXPECT_EQ(truncated.item->title.find('\xC3'), std::string::npos);
}

TEST(LedgerManagerTest, RecordsOnePriorityScorePerModelAndHumanWithValidation) {
  EXPECT_FALSE(LedgerPriorityScore::from_int(-1).has_value());
  EXPECT_FALSE(LedgerPriorityScore::from_int(101).has_value());
  EXPECT_TRUE(LedgerPriorityScore::from_int(0).has_value());
  EXPECT_TRUE(LedgerPriorityScore::from_int(100).has_value());

  EXPECT_EQ(normalize_ledger_priority_scorer("Human"), std::optional<std::string>("human"));
  EXPECT_EQ(normalize_ledger_priority_scorer("  USER  "), std::optional<std::string>("human"));
  EXPECT_EQ(normalize_ledger_priority_scorer(" GPT-5.4 "), std::optional<std::string>("gpt-5.4"));
  EXPECT_EQ(normalize_ledger_priority_scorer("Claude-Opus-4-6"),
            std::optional<std::string>("claude-opus-4-6"));
  EXPECT_FALSE(normalize_ledger_priority_scorer("   ").has_value());
  EXPECT_FALSE(normalize_ledger_priority_scorer("bad=name").has_value());
  EXPECT_FALSE(normalize_ledger_priority_scorer(std::string_view("a\x01"
                                                                 "b",
                                                                 3U))
                   .has_value());

  std::filesystem::path const dir = unique_test_dir("priority_scores");
  LedgerManager manager = LedgerManager::load_or_recover(dir);

  LedgerMutationResult const added = manager.add(
      LedgerAddRequest{
          .title = "Priority test item",
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "user",
          .priority_scores =
              {
                  LedgerPriorityScoreEntry{.scorer = "GPT-5.4", .score = must_score(80)},
                  LedgerPriorityScoreEntry{.scorer = "user", .score = must_score(90)},
                  LedgerPriorityScoreEntry{.scorer = "Claude-Opus-4-6", .score = must_score(70)},
              },
      },
      1000);
  ASSERT_TRUE(added.ok);
  if (!added.item.has_value()) {
    FAIL() << "expected added ledger item";
    return;
  }
  LedgerItemId const id = added.item->id;
  ASSERT_EQ(added.item->priority_scores.size(), 3U);
  EXPECT_EQ(added.item->priority_scores.at("human").value(), 90);
  EXPECT_EQ(added.item->priority_scores.at("gpt-5.4").value(), 80);
  EXPECT_EQ(added.item->priority_scores.at("claude-opus-4-6").value(), 70);

  std::vector<LedgerPriorityScoreEntry> const ordered =
      ordered_ledger_priority_scores(added.item->priority_scores);
  ASSERT_EQ(ordered.size(), 3U);
  EXPECT_EQ(ordered[0].scorer, "human");
  EXPECT_EQ(ordered[1].scorer, "claude-opus-4-6");
  EXPECT_EQ(ordered[2].scorer, "gpt-5.4");

  // Updating an existing model replaces that model's score (one score per model).
  LedgerMutationResult const replaced_model =
      manager.set_priority_score(id, "gpt-5.4", must_score(95), 1100);
  ASSERT_TRUE(replaced_model.ok);
  if (!replaced_model.item.has_value()) {
    FAIL() << "expected updated item";
    return;
  }
  EXPECT_EQ(replaced_model.item->priority_scores.size(), 3U);
  EXPECT_EQ(replaced_model.item->priority_scores.at("gpt-5.4").value(), 95);

  // Setting human score to 0 preserves the 0 entry rather than erasing it.
  LedgerMutationResult const zero_human =
      manager.set_priority_score(id, "Human", must_score(0), 1200);
  ASSERT_TRUE(zero_human.ok);
  if (!zero_human.item.has_value()) {
    FAIL() << "expected zero-scored item";
    return;
  }
  EXPECT_EQ(zero_human.item->priority_scores.size(), 3U);
  EXPECT_EQ(zero_human.item->priority_scores.at("human").value(), 0);

  // Regular metadata updates preserve existing priority scores untouched.
  LedgerMutationResult const metadata_updated = manager.update(
      LedgerUpdateRequest{
          .id = id,
          .title = "Updated title",
          .set_priority_scores = {},
          .clear_priority_scores = {},
      },
      1300);
  ASSERT_TRUE(metadata_updated.ok);
  if (!metadata_updated.item.has_value()) {
    FAIL() << "expected metadata updated item";
    return;
  }
  EXPECT_EQ(metadata_updated.item->priority_scores.size(), 3U);
  EXPECT_EQ(metadata_updated.item->priority_scores.at("human").value(), 0);

  // Clearing one scorer leaves others intact.
  LedgerMutationResult const cleared_model = manager.clear_priority_score(id, "GPT-5.4", 1400);
  ASSERT_TRUE(cleared_model.ok);
  if (!cleared_model.item.has_value()) {
    FAIL() << "expected item after clearing gpt-5.4";
    return;
  }
  EXPECT_EQ(cleared_model.item->priority_scores.size(), 2U);
  EXPECT_FALSE(cleared_model.item->priority_scores.contains("gpt-5.4"));
  EXPECT_EQ(cleared_model.item->priority_scores.at("human").value(), 0);
  EXPECT_EQ(cleared_model.item->priority_scores.at("claude-opus-4-6").value(), 70);

  // Clearing all remaining scores reverts the item to unscored and omits priorityScore in JSON.
  ASSERT_TRUE(manager.clear_priority_score(id, "human", 1500).ok);
  LedgerMutationResult const cleared_all =
      manager.clear_priority_score(id, "claude-opus-4-6", 1600);
  ASSERT_TRUE(cleared_all.ok);
  if (!cleared_all.item.has_value()) {
    FAIL() << "expected item after clearing all scores";
    return;
  }
  EXPECT_TRUE(cleared_all.item->priority_scores.empty());
  std::optional<std::string> const unscored_json = serialize_ledger_item_json(*cleared_all.item);
  if (!unscored_json.has_value()) {
    FAIL() << "expected unscored ledger item JSON";
    return;
  }
  EXPECT_EQ(unscored_json->find("\"priorityScore\""), std::string::npos);
  EXPECT_NE(unscored_json->find("\"priorityScores\":[]"), std::string::npos);

  // Enforces maximum distinct scorers limit while still allowing overwrites.
  for (std::size_t idx = 0U; idx < MAX_LEDGER_PRIORITY_SCORES; ++idx) {
    ASSERT_TRUE(
        manager.set_priority_score(id, "model-" + std::to_string(idx), must_score(50), 2000).ok);
  }
  EXPECT_TRUE(manager.set_priority_score(id, "model-0", must_score(99), 2001).ok);
  LedgerMutationResult const overflow =
      manager.set_priority_score(id, "model-overflow", must_score(10), 2002);
  EXPECT_FALSE(overflow.ok);
  EXPECT_TRUE(overflow.error.has_value());
}

TEST(LedgerManagerTest, SortsItemsByOptionalPriorityScoreDescendingWithUnscoredLast) {
  std::filesystem::path const dir = unique_test_dir("priority_sort");
  LedgerManager manager = LedgerManager::load_or_recover(dir);

  auto add_item = [&](std::string title, std::int64_t ts,
                      std::vector<LedgerPriorityScoreEntry> scores = {}) -> LedgerItemId {
    LedgerMutationResult const res = manager.add(
        LedgerAddRequest{
            .title = std::move(title),
            .details = {},
            .repository_root = {},
            .suggested_branch = {},
            .tags = {},
            .created_by = "user",
            .priority_scores = std::move(scores),
        },
        ts);
    EXPECT_TRUE(res.ok);
    if (!res.item.has_value()) {
      throw std::runtime_error("expected added ledger item");
    }
    return res.item->id;
  };

  // Exact rational comparison: (100 + 90 + 90) / 3 = 93.333... beats 93.
  LedgerItemId const unscored_newest = add_item("Unscored newest", 5000);
  LedgerItemId const scored_zero = add_item(
      "Scored zero", 1000, {LedgerPriorityScoreEntry{.scorer = "human", .score = must_score(0)}});
  LedgerItemId const scored_93 = add_item(
      "Scored 93", 4000, {LedgerPriorityScoreEntry{.scorer = "human", .score = must_score(93)}});
  LedgerItemId const scored_93_3 =
      add_item("Scored 93.3", 2000,
               {
                   LedgerPriorityScoreEntry{.scorer = "human", .score = must_score(100)},
                   LedgerPriorityScoreEntry{.scorer = "gpt-5.4", .score = must_score(90)},
                   LedgerPriorityScoreEntry{.scorer = "claude-opus-4-6", .score = must_score(90)},
               });
  LedgerItemId const unscored_older = add_item("Unscored older", 3000);
  LedgerItemId const active_low =
      add_item("Active low priority", 1500,
               {LedgerPriorityScoreEntry{.scorer = "human", .score = must_score(10)}});
  ASSERT_TRUE(manager.set_status(active_low, LedgerItemStatus::IN_PROGRESS, 1500).ok);

  std::vector<LedgerItem> const& items = manager.items();
  ASSERT_EQ(items.size(), 6U);
  // IN_PROGRESS stays ahead of OPEN.
  EXPECT_EQ(items[0].id, active_low);
  // Within OPEN: 93.333... > 93 > 0 > unscored newest > unscored older.
  EXPECT_EQ(items[1].id, scored_93_3);
  EXPECT_EQ(items[2].id, scored_93);
  EXPECT_EQ(items[3].id, scored_zero);
  EXPECT_EQ(items[4].id, unscored_newest);
  EXPECT_EQ(items[5].id, unscored_older);

  // Verify JSON serialization of score 0 includes priorityScore:0.
  std::optional<std::string> const zero_json = serialize_ledger_item_json(items[3]);
  if (!zero_json.has_value()) {
    FAIL() << "expected zero-scored item JSON";
    return;
  }
  EXPECT_NE(zero_json->find("\"priorityScore\":0"), std::string::npos);

  // Verify format_ledger_priority_score integer-tenths formatting.
  EXPECT_EQ(format_ledger_priority_score(summarize_ledger_priority(items[1].priority_scores)),
            "93.3");
  EXPECT_EQ(format_ledger_priority_score(summarize_ledger_priority(items[2].priority_scores)),
            "93");
  EXPECT_EQ(format_ledger_priority_score(summarize_ledger_priority(items[3].priority_scores)), "0");

  // Reloading from disk preserves priority-based sort order.
  LedgerManager const reloaded = LedgerManager::load(dir);
  ASSERT_EQ(reloaded.items().size(), 6U);
  EXPECT_EQ(reloaded.items()[1].id, scored_93_3);
  EXPECT_EQ(reloaded.items()[3].id, scored_zero);
}

TEST(LedgerManagerTest, RedispatchClearsIncompatibleLinkedDestination) {
  std::filesystem::path const dir = unique_test_dir("redispatch");
  LedgerManager manager = LedgerManager::load_or_recover(dir);

  LedgerMutationResult const added = manager.add(
      LedgerAddRequest{
          .title = "Redispatch test item",
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "user",
          .priority_scores = {},
      },
      100);
  ASSERT_TRUE(added.ok);
  if (!added.item.has_value()) {
    FAIL() << "expected added ledger item";
    return;
  }
  LedgerItemId const item_id = added.item->id;

  // Dispatch as multi-agent discussion first.
  LedgerMutationResult const as_disc = manager.record_dispatch(
      LedgerDispatchRecord{
          .id = item_id,
          .mode = LedgerDispatchMode::MULTI_AGENT_DISCUSSION,
          .provider = "discussion",
          .tray_key = "anonymous:1",
          .session_id = std::nullopt,
          .discussion_id = "disc-7",
      },
      200);
  ASSERT_TRUE(as_disc.ok);
  if (!as_disc.item.has_value()) {
    FAIL() << "expected discussion dispatch item";
    return;
  }
  EXPECT_EQ(as_disc.item->dispatch_mode, LedgerDispatchMode::MULTI_AGENT_DISCUSSION);
  EXPECT_EQ(as_disc.item->linked_discussion_id, std::optional<std::string>("disc-7"));
  EXPECT_EQ(as_disc.item->linked_session_id, std::nullopt);

  // Redispatch to single agent must clear stale linked_discussion_id.
  LedgerMutationResult const as_single = manager.record_dispatch(
      LedgerDispatchRecord{
          .id = item_id,
          .mode = LedgerDispatchMode::SINGLE_AGENT,
          .provider = "codex",
          .tray_key = "anonymous:2",
          .session_id = "agent-9",
          .discussion_id = std::nullopt,
      },
      300);
  ASSERT_TRUE(as_single.ok);
  if (!as_single.item.has_value()) {
    FAIL() << "expected single-agent redispatch item";
    return;
  }
  EXPECT_EQ(as_single.item->dispatch_mode, LedgerDispatchMode::SINGLE_AGENT);
  EXPECT_EQ(as_single.item->linked_discussion_id, std::nullopt);
  EXPECT_EQ(as_single.item->linked_session_id, std::optional<std::string>("agent-9"));

  // Redispatch back to a new discussion must clear stale linked_session_id.
  LedgerMutationResult const as_disc2 = manager.record_dispatch(
      LedgerDispatchRecord{
          .id = item_id,
          .mode = LedgerDispatchMode::MULTI_AGENT_DISCUSSION,
          .provider = "discussion",
          .tray_key = "anonymous:1",
          .session_id = std::nullopt,
          .discussion_id = "disc-10",
      },
      400);
  ASSERT_TRUE(as_disc2.ok);
  if (!as_disc2.item.has_value()) {
    FAIL() << "expected second discussion dispatch item";
    return;
  }
  EXPECT_EQ(as_disc2.item->linked_discussion_id, std::optional<std::string>("disc-10"));
  EXPECT_EQ(as_disc2.item->linked_session_id, std::nullopt);

  // Discussion handoff populates both discussion_id and implementer session_id.
  LedgerMutationResult const handoff = manager.record_dispatch(
      LedgerDispatchRecord{
          .id = item_id,
          .mode = LedgerDispatchMode::MULTI_AGENT_DISCUSSION,
          .provider = "codex",
          .tray_key = "anonymous:1",
          .session_id = "agent-11",
          .discussion_id = "disc-10",
      },
      500);
  ASSERT_TRUE(handoff.ok);
  if (!handoff.item.has_value()) {
    FAIL() << "expected handoff dispatch item";
    return;
  }
  EXPECT_EQ(handoff.item->linked_discussion_id, std::optional<std::string>("disc-10"));
  EXPECT_EQ(handoff.item->linked_session_id, std::optional<std::string>("agent-11"));

  // Same-mode replacement discussion provisioning (discussion_id absent until provisioned)
  // must clear the previous linked_discussion_id so jump cannot target the stale discussion.
  LedgerMutationResult const repl = manager.record_dispatch(
      LedgerDispatchRecord{
          .id = item_id,
          .mode = LedgerDispatchMode::MULTI_AGENT_DISCUSSION,
          .provider = "discussion",
          .tray_key = "worktree:/tmp/new-wt",
          .session_id = std::nullopt,
          .discussion_id = std::nullopt,
      },
      600);
  ASSERT_TRUE(repl.ok);
  if (!repl.item.has_value()) {
    FAIL() << "expected replacement provisioning dispatch item";
    return;
  }
  EXPECT_EQ(repl.item->linked_discussion_id, std::nullopt);
  EXPECT_EQ(repl.item->linked_session_id, std::nullopt);
  EXPECT_EQ(repl.item->linked_tray_key, std::optional<std::string>("worktree:/tmp/new-wt"));
}

}  // namespace
}  // namespace moe::parent
