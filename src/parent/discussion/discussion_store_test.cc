#include "src/parent/discussion/discussion_store.h"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "src/parent/discussion/discussion_reducer.h"
#include "src/parent/discussion/discussion_store.pb.h"
#include "src/parent/test/support/environment_guard.h"

namespace moe::parent {
namespace {

template <typename T>
T const& require_value(std::optional<T> const& opt) {
  if (!opt.has_value()) {
    throw std::logic_error("expected optional to have value");
  }
  return opt.value();
}

std::filesystem::path unique_temp_dir(std::string const& name) {
  char const* const tmp = std::getenv("TEST_TMPDIR");
  std::filesystem::path const base = (tmp != nullptr && tmp[0] != '\0')
                                         ? std::filesystem::path(tmp)
                                         : std::filesystem::temp_directory_path();
  std::filesystem::path const dir = base / ("moe_discussion_store_test_" + name);
  std::error_code ignored;
  std::filesystem::remove_all(dir, ignored);
  std::filesystem::create_directories(dir);
  return dir;
}

TEST(DiscussionStoreTest, DefaultPathResolvesOutsideProjectRepos) {
  test_support::EnvironmentGuard const moe_guard("MOE_STATE_DIRECTORY");
  test_support::EnvironmentGuard const xdg_guard("XDG_STATE_HOME");
  test_support::EnvironmentGuard const home_guard("HOME");

  ::setenv("MOE_STATE_DIRECTORY", "/tmp/moe-custom-state", 1);
  EXPECT_EQ(DiscussionStore::default_path(), "/tmp/moe-custom-state/discussions.pb");

  ::unsetenv("MOE_STATE_DIRECTORY");
  ::setenv("XDG_STATE_HOME", "/tmp/xdg-state", 1);
  EXPECT_EQ(DiscussionStore::default_path(), "/tmp/xdg-state/my-opiniated-editor/discussions.pb");

  ::unsetenv("XDG_STATE_HOME");
  ::setenv("HOME", "/tmp/user-home", 1);
  EXPECT_EQ(DiscussionStore::default_path(),
            "/tmp/user-home/.local/state/my-opiniated-editor/discussions.pb");

  // P8: Reject relative state directory environment values so discussions.pb never lands inside a
  // project working tree.
  ::setenv("MOE_STATE_DIRECTORY", "relative/state", 1);
  EXPECT_THROW(static_cast<void>(DiscussionStore::default_path()), std::runtime_error);
  ::unsetenv("MOE_STATE_DIRECTORY");
  ::setenv("XDG_STATE_HOME", "relative/xdg", 1);
  EXPECT_THROW(static_cast<void>(DiscussionStore::default_path()), std::runtime_error);
  ::unsetenv("XDG_STATE_HOME");
  ::setenv("HOME", "relative/home", 1);
  EXPECT_THROW(static_cast<void>(DiscussionStore::default_path()), std::runtime_error);
}

TEST(DiscussionStoreTest, RoundTripsDiscussionsAndReconcilesRestart) {
  std::filesystem::path const dir = unique_temp_dir("roundtrip");
  std::filesystem::path const store_file = dir / "state" / "discussions.pb";
  DiscussionStore const store(store_file);

  // Missing file loads cleanly as empty.
  EXPECT_TRUE(store.load().empty());

  Discussion working = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-working"),
          .topic = "Non-git external project design",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:2",
                  .tray_label = "scratch-notes",
                  .workspace_path = dir / "external_project",
                  .is_git_repository = false,
              },
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(1000));
  std::optional<DiscussionDispatchPlan> const maybe_p1 = next_discussion_dispatch(working);
  DiscussionDispatchPlan const& p1 = require_value(maybe_p1);
  mark_turn_dispatched(working, p1, DiscussionTimestamp(1100));

  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.prose = "Minimal design";
  t1.brief = "Keep state external";
  t1.refs = {"notes.md:1"};
  t1.working_assumptions = {"No git repo required"};
  t1.points = {
      DiscussionDecisionPoint{
          .id = DecisionPointId("p1"),
          .revision = 1U,
          .title = "State path",
          .recommendation = "Store under XDG state dir",
          .raised_by = AgentProvider::ANTIGRAVITY,
      },
  };
  t1.point_stances = {
      DiscussionPointStance{
          .point_id = DecisionPointId("p1"),
          .revision = 1U,
          .provider = AgentProvider::ANTIGRAVITY,
          .stance = DiscussionPointStanceKind::SUPPORT,
          .rationale = "Never pollutes project tree",
      },
  };
  t1.trail = {
      DiscussionTrailItem{
          .title = "Storage",
          .attribution = "Agy",
          .summary = "Stored outside worktree",
          .source_turns = {1U},
      },
  };
  t1.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "u1",
          .question = "Keep state outside repo?",
          .options = {"Yes", "No"},
          .recommendation = "Yes",
      },
  };
  EXPECT_TRUE(
      apply_discussion_turn(working,
                            DiscussionTurnCommitInput{
                                .attempt_id = p1.attempt_id,
                                .provider = p1.provider,
                                .role = p1.role,
                                .payload = std::move(t1),
                                .stderr_diagnostics = std::string("raw non-utf8 \xff\xfe\x80 tail"),
                                .tool_denial_detected = true,
                                .dispatched_nudge_sequence = p1.max_nudge_sequence,
                            },
                            DiscussionTimestamp(1200)));

  // Queue a user nudge with explicit answered_decision_ids while turn 2 is in flight.
  std::optional<DiscussionDispatchPlan> const maybe_p2 = next_discussion_dispatch(working);
  mark_turn_dispatched(working, require_value(maybe_p2), DiscussionTimestamp(1300));
  append_discussion_nudge(working, "Yes, external state only.", DiscussionTimestamp(1350), {"u1"});
  working.bound_implementer_session_id = AgentSessionId("sess-99");
  working.bound_implementer_provider = AgentProvider::CODEX;
  working.approved_handoff_prompt = "Implement the approved brief carefully.";
  working.ledger_item_id = "ledger-42";

  Discussion finished = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-done"),
          .topic = "Done topic",
          .location =
              DiscussionLocation{
                  .tray_key = "worktree:/tmp/repo",
                  .tray_label = "repo",
                  .workspace_path = "/tmp/repo",
                  .is_git_repository = true,
              },
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(2000));
  DiscussionDispatchPlan const fp1 = require_value(next_discussion_dispatch(finished));
  mark_turn_dispatched(finished, fp1, DiscussionTimestamp(2100));
  ParsedDiscussionTurnPayload ft1;
  ft1.verdict = DiscussionTurnVerdict::PROPOSAL;
  ft1.brief = "Settled brief";
  ft1.points = {
      DiscussionDecisionPoint{
          .id = DecisionPointId("p1"),
          .revision = 1U,
          .title = "Core",
          .recommendation = "Keep simple",
          .raised_by = fp1.provider,
      },
  };
  ft1.point_stances = {
      DiscussionPointStance{
          .point_id = DecisionPointId("p1"),
          .revision = 1U,
          .provider = fp1.provider,
          .stance = DiscussionPointStanceKind::SUPPORT,
          .rationale = "Clean",
      },
  };
  EXPECT_TRUE(apply_discussion_turn(finished,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = fp1.attempt_id,
                                        .provider = fp1.provider,
                                        .role = fp1.role,
                                        .payload = std::move(ft1),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = fp1.max_nudge_sequence,
                                    },
                                    DiscussionTimestamp(2200)));
  DiscussionDispatchPlan const fp2 = require_value(next_discussion_dispatch(finished));
  mark_turn_dispatched(finished, fp2, DiscussionTimestamp(2300));
  ParsedDiscussionTurnPayload ft2;
  ft2.verdict = DiscussionTurnVerdict::AGREED;
  ft2.point_stances = {
      DiscussionPointStance{
          .point_id = DecisionPointId("p1"),
          .revision = 1U,
          .provider = fp2.provider,
          .stance = DiscussionPointStanceKind::SUPPORT,
          .rationale = "Endorsed",
      },
  };
  EXPECT_TRUE(apply_discussion_turn(finished,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = fp2.attempt_id,
                                        .provider = fp2.provider,
                                        .role = fp2.role,
                                        .payload = std::move(ft2),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = fp2.max_nudge_sequence,
                                    },
                                    DiscussionTimestamp(2400)));
  ASSERT_EQ(finished.state, AgentSessionState::UNREAD_FINISHED);
  ASSERT_EQ(finished.resolution_status, DiscussionResolutionStatus::VERIFIED);

  store.save({working, finished});

  // Verify 0600 permissions.
  struct stat info{};
  ASSERT_EQ(::stat(store_file.c_str(), &info), 0);
  EXPECT_EQ(info.st_mode & 0777, 0600);

  // Verify exact round-trip before restart reconciliation.
  std::vector<Discussion> const loaded = store.load();
  ASSERT_EQ(loaded.size(), 2U);
  EXPECT_EQ(loaded[0], working);
  EXPECT_EQ(loaded[1], finished);

  // Verify restart reconciliation marks WORKING -> NEEDS_ACTION (INTERRUPTED) while preserving
  // prior committed turns and leaving UNREAD_FINISHED untouched.
  std::vector<Discussion> const reconciled =
      store.load_and_reconcile_restart(DiscussionTimestamp(9000));
  ASSERT_EQ(reconciled.size(), 2U);
  EXPECT_EQ(reconciled[0].state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(reconciled[0].needs_action_reason, DiscussionNeedsActionReason::INTERRUPTED);
  EXPECT_EQ(reconciled[0].turns.size(), 1U);
  EXPECT_FALSE(reconciled[0].location.is_git_repository);
  EXPECT_EQ(reconciled[1].state, AgentSessionState::UNREAD_FINISHED);
  // P9: Verify failure with raw non-UTF-8 stderr persists BOTH sanitized status_detail AND raw
  // bounded last_failure_diagnostics across save/load!
  Discussion failed = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-failed"),
          .topic = "Failed turn diagnostics",
          .location =
              DiscussionLocation{
                  .tray_key = "worktree:/tmp/repo",
                  .tray_label = "repo",
                  .workspace_path = "/tmp/repo",
                  .is_git_repository = true,
              },
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(3000));
  std::optional<DiscussionDispatchPlan> const maybe_fp = next_discussion_dispatch(failed);
  DiscussionDispatchPlan const& fp = require_value(maybe_fp);
  mark_turn_dispatched(failed, fp, DiscussionTimestamp(3050));
  std::string const raw_diag("\xff\xfe\x80\xed\xa0\x80 raw failure bytes");
  EXPECT_TRUE(apply_discussion_turn_failure(
      failed,
      DiscussionTurnFailureInput{
          .attempt_id = fp.attempt_id,
          .message = std::string(
              "codex exited: \xff\xfe\x80 surrogate \xed\xa0\x80 overlong \xe0\x80\xaf"),
          .stderr_diagnostics = raw_diag,
          .blocking_tool_denial = false,
      },
      DiscussionTimestamp(3100)));
  store.save({failed});
  std::vector<Discussion> const loaded_failed = store.load();
  ASSERT_EQ(loaded_failed.size(), 1U);
  EXPECT_EQ(loaded_failed[0], failed);
  EXPECT_EQ(require_value(loaded_failed[0].status_detail).find("\xed\xa0\x80"), std::string::npos);
  EXPECT_EQ(loaded_failed[0].last_failure_diagnostics, raw_diag);
}

TEST(DiscussionStoreTest, RejectsCorruptAndSemanticallyInvalidPersistedRecords) {
  std::filesystem::path const dir = unique_temp_dir("corrupt");
  std::filesystem::path const store_file = dir / "discussions.pb";
  std::ofstream out(store_file, std::ios::binary);
  out << "not-valid-protobuf-bytes-at-all";
  out.close();

  DiscussionStore const store(store_file);
  EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);

  // P8: Syntactically valid protobuf with zero participants must be rejected on load!
  auto write_record = [&](discussion_persistence::DiscussionStoreRecord const& rec) {
    std::string bytes;
    ASSERT_TRUE(rec.SerializeToString(&bytes));
    std::ofstream file(store_file, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.close();
  };

  auto make_valid_record = []() {
    discussion_persistence::DiscussionStoreRecord rec;
    rec.set_format_version(DiscussionStore::FORMAT_VERSION);
    auto* const d = rec.add_discussions();
    d->set_id("disc-1");
    d->set_topic("Valid topic");
    d->set_workspace_path("/tmp/project");
    d->add_participants(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
    d->add_participants(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
    d->set_state(discussion_persistence::DISCUSSION_STATE_SEEN_IDLE);
    d->set_resolution_status(
        discussion_persistence::DISCUSSION_RESOLUTION_STATUS_UNVERIFIED_PENDING);
    d->set_burst_number(1U);
    d->set_next_attempt_id(1U);
    return rec;
  };

  // R10: Relative explicit DiscussionStore path is rejected, and saving inside a discussion's
  // workspace_path is rejected.
  EXPECT_THROW(static_cast<void>(DiscussionStore("relative/discussions.pb")),
               std::invalid_argument);
  DiscussionStore const inside_ws_store(dir / "project" / "discussions.pb");
  Discussion ws_disc = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-ws"),
          .topic = "Check path",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "ws",
                  .workspace_path = dir / "project",
                  .is_git_repository = false,
              },
      },
      DiscussionTimestamp(100));
  EXPECT_THROW(inside_ws_store.save({ws_disc}), std::invalid_argument);

  // F3: Symlink inside workspace pointing outside workspace MUST still be rejected because atomic
  // temp-file creation and rename() operate on store_path.parent_path() inside the workspace!
  std::filesystem::create_directories(dir / "project");
  std::filesystem::create_directories(dir / "outside_target");
  std::filesystem::path const ws_symlink = dir / "project" / "discussions.pb";
  std::filesystem::create_symlink(dir / "outside_target" / "discussions.pb", ws_symlink);
  DiscussionStore const symlink_ws_store(ws_symlink);
  EXPECT_THROW(symlink_ws_store.save({ws_disc}), std::invalid_argument);
  EXPECT_TRUE(std::filesystem::is_symlink(ws_symlink));

  // Direct symlink store destination outside workspace is also rejected so rename() never
  // silently clobbers a symlink.
  std::filesystem::path const outside_symlink = dir / "outside_link.pb";
  std::filesystem::create_symlink(dir / "outside_target" / "discussions.pb", outside_symlink);
  DiscussionStore const symlink_out_store(outside_symlink);
  EXPECT_THROW(symlink_out_store.save({ws_disc}), std::invalid_argument);
  EXPECT_TRUE(std::filesystem::is_symlink(outside_symlink));

  // Legacy format version 1 is rejected as unsupported format (not corruption).
  discussion_persistence::DiscussionStoreRecord legacy_v1 = make_valid_record();
  legacy_v1.set_format_version(1U);
  write_record(legacy_v1);
  EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreUnsupportedFormatError);

  // Zero participants -> rejected.
  discussion_persistence::DiscussionStoreRecord zero_participants = make_valid_record();
  zero_participants.mutable_discussions(0)->clear_participants();
  write_record(zero_participants);
  EXPECT_THROW(static_cast<void>(store.load()), std::invalid_argument);

  // Relative workspace path -> rejected.
  discussion_persistence::DiscussionStoreRecord rel_workspace = make_valid_record();
  rel_workspace.mutable_discussions(0)->set_workspace_path("relative/path");
  write_record(rel_workspace);
  EXPECT_THROW(static_cast<void>(store.load()), std::invalid_argument);

  // Point revision 0 -> rejected.
  discussion_persistence::DiscussionStoreRecord zero_rev = make_valid_record();
  auto* const pt = zero_rev.mutable_discussions(0)->add_current_points();
  pt->set_id("p1");
  pt->set_revision(0U);
  write_record(zero_rev);
  EXPECT_THROW(static_cast<void>(store.load()), std::invalid_argument);

  // Duplicate discussion ID -> rejected.
  discussion_persistence::DiscussionStoreRecord dup_ids = make_valid_record();
  *dup_ids.add_discussions() = dup_ids.discussions(0);
  write_record(dup_ids);
  EXPECT_THROW(static_cast<void>(store.load()), std::invalid_argument);

  // R10: VERIFIED record without brief/points/stances -> rejected!
  discussion_persistence::DiscussionStoreRecord fake_verified = make_valid_record();
  fake_verified.mutable_discussions(0)->set_resolution_status(
      discussion_persistence::DISCUSSION_RESOLUTION_STATUS_VERIFIED);
  write_record(fake_verified);
  EXPECT_THROW(static_cast<void>(store.load()), std::invalid_argument);

  // R10: Inconsistent active_attempt_id metadata (missing provider/role or non-WORKING state) ->
  // rejected!
  discussion_persistence::DiscussionStoreRecord bad_active = make_valid_record();
  bad_active.mutable_discussions(0)->set_next_attempt_id(2U);
  bad_active.mutable_discussions(0)->set_active_attempt_id(1U);
  write_record(bad_active);
  EXPECT_THROW(static_cast<void>(store.load()), std::invalid_argument);

  discussion_persistence::DiscussionStoreRecord non_working_active = make_valid_record();
  non_working_active.mutable_discussions(0)->set_next_attempt_id(2U);
  non_working_active.mutable_discussions(0)->set_active_attempt_id(1U);
  non_working_active.mutable_discussions(0)->set_active_turn_provider(
      discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  non_working_active.mutable_discussions(0)->set_active_turn_role(
      discussion_persistence::DISCUSSION_TURN_ROLE_PROPOSER);
  write_record(non_working_active);
  EXPECT_THROW(static_cast<void>(store.load()), std::invalid_argument);
}

TEST(DiscussionStoreTest, MigratesOversizedLegacyIdentifiersWithoutQuarantiningStore) {
  std::filesystem::path const dir = unique_temp_dir("legacy_oversized_ids");
  std::filesystem::path const store_file = dir / "discussions.pb";

  // R5-H7: Construct a previous-format store containing a >128-byte provider-generated point ID
  // alongside an ordinary discussion. Loading MUST migrate the legacy ID deterministically rather
  // than throwing DiscussionStoreCorruptError and quarantining unrelated discussions!
  std::string const legacy_point_id = "point_" + std::string(160U, 'x');
  discussion_persistence::DiscussionStoreRecord rec;
  rec.set_format_version(DiscussionStore::FORMAT_VERSION);

  auto* const legacy = rec.add_discussions();
  legacy->set_id("disc-legacy");
  legacy->set_topic("Legacy oversized point ID");
  legacy->set_workspace_path("/tmp/legacy-project");
  legacy->add_participants(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
  legacy->add_participants(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  legacy->set_state(discussion_persistence::DISCUSSION_STATE_SEEN_IDLE);
  legacy->set_resolution_status(discussion_persistence::DISCUSSION_RESOLUTION_STATUS_VERIFIED);
  legacy->set_burst_number(1U);
  legacy->set_next_attempt_id(3U);
  legacy->set_brief_revision(1U);
  legacy->set_summary_revision(2U);
  legacy->set_current_brief("Legacy brief");
  auto* const pt = legacy->add_current_points();
  pt->set_id(legacy_point_id);
  pt->set_revision(1U);
  pt->set_title("Legacy decision");
  pt->set_recommendation("Keep");
  auto* const st1 = legacy->add_current_stances();
  st1->set_point_id(legacy_point_id);
  st1->set_revision(1U);
  st1->set_brief_revision(1U);
  st1->set_provider(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
  st1->set_stance(discussion_persistence::DISCUSSION_POINT_STANCE_KIND_SUPPORT);
  st1->set_rationale("Agy agrees");
  st1->set_turn_number(1U);
  auto* const st2 = legacy->add_current_stances();
  st2->set_point_id(legacy_point_id);
  st2->set_revision(1U);
  st2->set_brief_revision(1U);
  st2->set_provider(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  st2->set_stance(discussion_persistence::DISCUSSION_POINT_STANCE_KIND_SUPPORT);
  st2->set_rationale("Codex agrees");
  st2->set_turn_number(2U);
  auto* const turn = legacy->add_turns();
  turn->set_turn_number(1U);
  turn->set_burst_number(1U);
  turn->set_provider(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
  turn->set_role(discussion_persistence::DISCUSSION_TURN_ROLE_PROPOSER);
  turn->set_verdict(discussion_persistence::DISCUSSION_TURN_VERDICT_PROPOSAL);
  turn->set_brief_revision(1U);
  auto* const turn_pt = turn->add_points();
  turn_pt->set_id(legacy_point_id);
  turn_pt->set_revision(1U);
  turn_pt->set_title("Legacy decision");
  turn_pt->set_recommendation("Keep");
  auto* const turn_st = turn->add_point_stances();
  turn_st->set_point_id(legacy_point_id);
  turn_st->set_revision(1U);
  turn_st->set_brief_revision(1U);
  turn_st->set_provider(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
  turn_st->set_stance(discussion_persistence::DISCUSSION_POINT_STANCE_KIND_SUPPORT);
  turn_st->set_rationale("Agy agrees");
  turn_st->set_turn_number(1U);
  auto* const turn2 = legacy->add_turns();
  turn2->set_turn_number(2U);
  turn2->set_burst_number(1U);
  turn2->set_provider(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  turn2->set_role(discussion_persistence::DISCUSSION_TURN_ROLE_REVIEWER);
  turn2->set_verdict(discussion_persistence::DISCUSSION_TURN_VERDICT_AGREED);
  turn2->set_brief_revision(1U);
  auto* const turn2_st = turn2->add_point_stances();
  turn2_st->set_point_id(legacy_point_id);
  turn2_st->set_revision(1U);
  turn2_st->set_brief_revision(1U);
  turn2_st->set_provider(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  turn2_st->set_stance(discussion_persistence::DISCUSSION_POINT_STANCE_KIND_SUPPORT);
  turn2_st->set_rationale("Codex agrees");
  turn2_st->set_turn_number(2U);

  // R6-H6: Historical user decision & answered nudge containing an internal newline MUST also
  // migrate cleanly on load without quarantining the companion discussion!
  std::string const legacy_ctrl_dec_id = "u1\nlegacy";
  auto* const legacy_dec_disc = rec.add_discussions();
  legacy_dec_disc->set_id("disc-legacy-dec");
  legacy_dec_disc->set_topic("Legacy control-char decision ID");
  legacy_dec_disc->set_workspace_path("/tmp/legacy-dec-project");
  legacy_dec_disc->add_participants(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
  legacy_dec_disc->add_participants(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  legacy_dec_disc->set_state(discussion_persistence::DISCUSSION_STATE_NEEDS_ACTION);
  legacy_dec_disc->set_needs_action_reason(
      discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_BATCHED_USER_DECISION);
  legacy_dec_disc->set_resolution_status(
      discussion_persistence::DISCUSSION_RESOLUTION_STATUS_NEEDS_USER_DECISION);
  legacy_dec_disc->set_burst_number(1U);
  legacy_dec_disc->set_next_attempt_id(2U);
  auto* const legacy_dec = legacy_dec_disc->add_batched_user_decisions();
  legacy_dec->set_id(legacy_ctrl_dec_id);
  legacy_dec->set_question("Historical control-char decision");
  legacy_dec->add_options("Keep");
  auto* const legacy_nudge = legacy_dec_disc->add_nudges();
  legacy_nudge->set_sequence(1U);
  legacy_nudge->set_message("Proceed");
  legacy_nudge->add_answered_decision_ids(legacy_ctrl_dec_id);
  legacy_nudge->set_addressed(true);

  auto* const ordinary = rec.add_discussions();
  ordinary->set_id("disc-ordinary");
  ordinary->set_topic("Ordinary companion discussion");
  ordinary->set_workspace_path("/tmp/ordinary-project");
  ordinary->add_participants(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
  ordinary->add_participants(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  ordinary->set_state(discussion_persistence::DISCUSSION_STATE_SEEN_IDLE);
  ordinary->set_resolution_status(
      discussion_persistence::DISCUSSION_RESOLUTION_STATUS_UNVERIFIED_PENDING);
  ordinary->set_burst_number(1U);
  ordinary->set_next_attempt_id(1U);

  std::string bytes;
  ASSERT_TRUE(rec.SerializeToString(&bytes));
  {
    std::ofstream file(store_file, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }

  DiscussionStore const store(store_file);
  std::vector<Discussion> const loaded = store.load();
  ASSERT_EQ(loaded.size(), 3U);
  EXPECT_EQ(loaded[0].id, DiscussionId("disc-legacy"));
  EXPECT_EQ(loaded[1].id, DiscussionId("disc-legacy-dec"));
  EXPECT_EQ(loaded[2].id, DiscussionId("disc-ordinary"));
  ASSERT_EQ(loaded[0].current_points.size(), 1U);
  ASSERT_EQ(loaded[0].current_stances.size(), 2U);
  EXPECT_LE(loaded[0].current_points[0].id.value().size(), 128U);
  EXPECT_EQ(loaded[0].current_stances[0].point_id, loaded[0].current_points[0].id);
  EXPECT_EQ(loaded[0].current_stances[1].point_id, loaded[0].current_points[0].id);
  ASSERT_EQ(loaded[0].turns.size(), 2U);
  ASSERT_EQ(loaded[0].turns[0].points.size(), 1U);
  EXPECT_EQ(loaded[0].turns[0].points[0].id, loaded[0].current_points[0].id);
  ASSERT_EQ(loaded[0].turns[1].point_stances.size(), 1U);
  EXPECT_EQ(loaded[0].turns[1].point_stances[0].point_id, loaded[0].current_points[0].id);
  ASSERT_EQ(loaded[1].batched_user_decisions.size(), 1U);
  EXPECT_TRUE(is_valid_discussion_identifier(loaded[1].batched_user_decisions[0].id));
  ASSERT_EQ(loaded[1].nudges.size(), 1U);
  ASSERT_EQ(loaded[1].nudges[0].answered_decision_ids.size(), 1U);
  EXPECT_EQ(loaded[1].nudges[0].answered_decision_ids[0], loaded[1].batched_user_decisions[0].id);

  // Round-trip save & reload stays identical!
  store.save(loaded);
  std::vector<Discussion> const reloaded = store.load();
  EXPECT_EQ(reloaded, loaded);
}

TEST(DiscussionStoreTest, LegacyIdentifierMigrationAvoidsCollisionsWithExistingValidIds) {
  std::filesystem::path const root = unique_temp_dir("r7-legacy-id-collision");
  std::filesystem::path const store_file = root / "discussions.pb";

  // R7-H4: Astra's exact collision counterexamples:
  // 1. User decisions: "u1\nlegacy" whose default migration output is "u1legacy_36d6b06583fd4db7",
  //    coexisting in the same discussion with literal valid ID "u1legacy_36d6b06583fd4db7".
  // 2. Decision points: 129 copies of 'a' whose default migration output is
  //    111*'a' + "_c12cb024a2e5551c", coexisting with that literal valid point ID.
  std::string const legacy_ctrl_dec_id = "u1\nlegacy";
  std::string const colliding_valid_dec_id = "u1legacy_36d6b06583fd4db7";
  std::string const legacy_long_pt_id(129U, 'a');
  std::string const colliding_valid_pt_id = std::string(111U, 'a') + "_c12cb024a2e5551c";

  discussion_persistence::DiscussionStoreRecord rec;
  rec.set_format_version(DiscussionStore::FORMAT_VERSION);

  auto* const disc_points = rec.add_discussions();
  disc_points->set_id("disc-collision-points");
  disc_points->set_topic("Point ID collision migration");
  disc_points->set_workspace_path("/tmp/collision-points");
  disc_points->add_participants(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
  disc_points->add_participants(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  disc_points->set_state(discussion_persistence::DISCUSSION_STATE_UNREAD_FINISHED);
  disc_points->set_resolution_status(discussion_persistence::DISCUSSION_RESOLUTION_STATUS_VERIFIED);
  disc_points->set_burst_number(1U);
  disc_points->set_brief_revision(1U);
  disc_points->set_next_attempt_id(3U);
  disc_points->set_current_brief("Both colliding point IDs preserved distinctly.");

  for (std::string const& pt_id : {legacy_long_pt_id, colliding_valid_pt_id}) {
    auto* const pt = disc_points->add_current_points();
    pt->set_id(pt_id);
    pt->set_revision(1U);
    pt->set_title("Title for " + pt_id.substr(0U, 8U));
    pt->set_recommendation("Rec");
    for (auto const prov : {discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY,
                            discussion_persistence::DISCUSSION_PROVIDER_CODEX}) {
      auto* const st = disc_points->add_current_stances();
      st->set_point_id(pt_id);
      st->set_revision(1U);
      st->set_brief_revision(1U);
      st->set_provider(prov);
      st->set_stance(discussion_persistence::DISCUSSION_POINT_STANCE_KIND_SUPPORT);
      st->set_rationale("Agreed");
      st->set_turn_number(prov == discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY ? 1U
                                                                                          : 2U);
    }
  }
  auto* const t1 = disc_points->add_turns();
  t1->set_turn_number(1U);
  t1->set_burst_number(1U);
  t1->set_provider(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
  t1->set_role(discussion_persistence::DISCUSSION_TURN_ROLE_PROPOSER);
  t1->set_verdict(discussion_persistence::DISCUSSION_TURN_VERDICT_PROPOSAL);
  t1->set_brief_revision(1U);
  t1->add_points()->set_id(legacy_long_pt_id);
  t1->mutable_points(0)->set_revision(1U);
  t1->add_points()->set_id(colliding_valid_pt_id);
  t1->mutable_points(1)->set_revision(1U);
  auto* const t2 = disc_points->add_turns();
  t2->set_turn_number(2U);
  t2->set_burst_number(1U);
  t2->set_provider(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  t2->set_role(discussion_persistence::DISCUSSION_TURN_ROLE_REVIEWER);
  t2->set_verdict(discussion_persistence::DISCUSSION_TURN_VERDICT_AGREED);
  t2->set_brief_revision(1U);

  auto* const disc_decs = rec.add_discussions();
  disc_decs->set_id("disc-collision-decs");
  disc_decs->set_topic("Decision ID collision migration");
  disc_decs->set_workspace_path("/tmp/collision-decs");
  disc_decs->add_participants(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
  disc_decs->add_participants(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  disc_decs->set_state(discussion_persistence::DISCUSSION_STATE_NEEDS_ACTION);
  disc_decs->set_needs_action_reason(
      discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_BATCHED_USER_DECISION);
  disc_decs->set_resolution_status(
      discussion_persistence::DISCUSSION_RESOLUTION_STATUS_NEEDS_USER_DECISION);
  disc_decs->set_burst_number(1U);
  disc_decs->set_next_attempt_id(2U);
  auto* const d_legacy = disc_decs->add_batched_user_decisions();
  d_legacy->set_id(legacy_ctrl_dec_id);
  d_legacy->set_question("Legacy control-char question");
  d_legacy->add_options("A");
  auto* const d_valid = disc_decs->add_batched_user_decisions();
  d_valid->set_id(colliding_valid_dec_id);
  d_valid->set_question("Already-valid colliding question");
  d_valid->add_options("B");
  auto* const n_ref = disc_decs->add_nudges();
  n_ref->set_sequence(1U);
  n_ref->set_message("Historical answer referencing legacy ID");
  n_ref->add_answered_decision_ids(legacy_ctrl_dec_id);
  n_ref->set_addressed(true);

  auto* const companion = rec.add_discussions();
  companion->set_id("disc-companion");
  companion->set_topic("Companion discussion");
  companion->set_workspace_path("/tmp/companion");
  companion->add_participants(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
  companion->add_participants(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  companion->set_state(discussion_persistence::DISCUSSION_STATE_SEEN_IDLE);
  companion->set_resolution_status(
      discussion_persistence::DISCUSSION_RESOLUTION_STATUS_UNVERIFIED_PENDING);
  companion->set_burst_number(1U);
  companion->set_next_attempt_id(1U);

  std::string bytes;
  ASSERT_TRUE(rec.SerializeToString(&bytes));
  {
    std::ofstream file(store_file, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }

  DiscussionStore const store(store_file);
  std::vector<Discussion> const loaded = store.load();
  ASSERT_EQ(loaded.size(), 3U);
  EXPECT_EQ(loaded[2].id, DiscussionId("disc-companion"));

  // Points: unchanged valid ID preserved verbatim; migrated legacy ID is distinct and consistent
  // across current_points, current_stances, and turn history!
  ASSERT_EQ(loaded[0].current_points.size(), 2U);
  std::string const migrated_pt_id = loaded[0].current_points[0].id.value();
  EXPECT_EQ(loaded[0].current_points[1].id.value(), colliding_valid_pt_id);
  EXPECT_NE(migrated_pt_id, colliding_valid_pt_id);
  EXPECT_TRUE(is_valid_discussion_identifier(migrated_pt_id));
  ASSERT_EQ(loaded[0].current_stances.size(), 4U);
  EXPECT_EQ(loaded[0].current_stances[0].point_id.value(), migrated_pt_id);
  EXPECT_EQ(loaded[0].current_stances[1].point_id.value(), migrated_pt_id);
  EXPECT_EQ(loaded[0].current_stances[2].point_id.value(), colliding_valid_pt_id);
  EXPECT_EQ(loaded[0].current_stances[3].point_id.value(), colliding_valid_pt_id);
  ASSERT_EQ(loaded[0].turns.size(), 2U);
  ASSERT_EQ(loaded[0].turns[0].points.size(), 2U);
  EXPECT_EQ(loaded[0].turns[0].points[0].id.value(), migrated_pt_id);
  EXPECT_EQ(loaded[0].turns[0].points[1].id.value(), colliding_valid_pt_id);

  // User decisions: unchanged valid ID preserved verbatim; migrated legacy ID is distinct and
  // consistent across batched_user_decisions and nudges[].answered_decision_ids!
  ASSERT_EQ(loaded[1].batched_user_decisions.size(), 2U);
  std::string const migrated_dec_id = loaded[1].batched_user_decisions[0].id;
  EXPECT_EQ(loaded[1].batched_user_decisions[1].id, colliding_valid_dec_id);
  EXPECT_NE(migrated_dec_id, colliding_valid_dec_id);
  EXPECT_TRUE(is_valid_discussion_identifier(migrated_dec_id));
  ASSERT_EQ(loaded[1].nudges.size(), 1U);
  ASSERT_EQ(loaded[1].nudges[0].answered_decision_ids.size(), 1U);
  EXPECT_EQ(loaded[1].nudges[0].answered_decision_ids[0], migrated_dec_id);

  // Save & reload stays 100% identical with zero aliasing and zero quarantine!
  store.save(loaded);
  std::vector<Discussion> const reloaded = store.load();
  EXPECT_EQ(reloaded, loaded);
}

TEST(DiscussionStoreTest, HistoricalWhitespaceDecisionIdsDoNotAliasWhenAnswered) {
  std::filesystem::path const dir = unique_temp_dir("r8_h5_whitespace_decision_ids");
  std::filesystem::create_directories(dir);
  std::filesystem::path const store_file = dir / "discussions.pb";

  // R8-H5: Historical persisted discussion containing two distinct valid IDs (" u" and "u").
  // Answering " u" must close ONLY " u", keep "u" open, and survive save + reload identically.
  discussion_persistence::DiscussionStoreRecord rec;
  rec.set_format_version(DiscussionStore::FORMAT_VERSION);
  auto* const disc = rec.add_discussions();
  disc->set_id("disc-ws");
  disc->set_topic("Whitespace decision ID preservation");
  disc->set_tray_key("anonymous:1");
  disc->set_tray_label("tray 1");
  disc->set_workspace_path("/tmp/ws-r8-h5");
  disc->set_state(discussion_persistence::DISCUSSION_STATE_NEEDS_ACTION);
  disc->set_needs_action_reason(
      discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_BATCHED_USER_DECISION);
  disc->set_resolution_status(
      discussion_persistence::DISCUSSION_RESOLUTION_STATUS_NEEDS_USER_DECISION);
  disc->add_participants(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
  disc->add_participants(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  disc->set_burst_number(1U);
  disc->set_next_attempt_id(2U);

  auto* const dec_spaced = disc->add_batched_user_decisions();
  dec_spaced->set_id(" u");
  dec_spaced->set_question("Spaced decision question");
  dec_spaced->add_options("Spaced A");
  dec_spaced->set_recommendation("Spaced A");
  dec_spaced->set_raised_at_nudge_sequence(0U);

  auto* const dec_plain = disc->add_batched_user_decisions();
  dec_plain->set_id("u");
  dec_plain->set_question("Plain decision question");
  dec_plain->add_options("Plain B");
  dec_plain->set_recommendation("Plain B");
  dec_plain->set_raised_at_nudge_sequence(0U);

  std::string bytes;
  ASSERT_TRUE(rec.SerializeToString(&bytes));
  {
    std::ofstream out(store_file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }

  DiscussionStore const store(store_file);
  std::vector<Discussion> loaded = store.load();
  ASSERT_EQ(loaded.size(), 1U);
  ASSERT_EQ(loaded[0].batched_user_decisions.size(), 2U);
  EXPECT_EQ(loaded[0].batched_user_decisions[0].id, " u");
  EXPECT_EQ(loaded[0].batched_user_decisions[1].id, "u");

  append_discussion_nudge(loaded[0], "Choose Spaced A", DiscussionTimestamp(2000), {" u"});
  ASSERT_EQ(loaded[0].batched_user_decisions.size(), 1U);
  EXPECT_EQ(loaded[0].batched_user_decisions[0].id, "u");
  ASSERT_EQ(loaded[0].nudges.size(), 1U);
  ASSERT_EQ(loaded[0].nudges[0].answered_decision_ids.size(), 1U);
  EXPECT_EQ(loaded[0].nudges[0].answered_decision_ids[0], " u");

  store.save(loaded);
  std::vector<Discussion> const reloaded = store.load();
  EXPECT_EQ(reloaded, loaded);
  ASSERT_EQ(reloaded.size(), 1U);
  ASSERT_EQ(reloaded[0].batched_user_decisions.size(), 1U);
  EXPECT_EQ(reloaded[0].batched_user_decisions[0].id, "u");
  ASSERT_EQ(reloaded[0].nudges.size(), 1U);
  ASSERT_EQ(reloaded[0].nudges[0].answered_decision_ids.size(), 1U);
  EXPECT_EQ(reloaded[0].nudges[0].answered_decision_ids[0], " u");
}

TEST(DiscussionStoreTest, UnifiedPriorityOrderRoundTripsAndIgnoresMalformedEntries) {
  std::filesystem::path const dir = unique_temp_dir("priority_roundtrip");
  std::filesystem::path const store_file = dir / "discussions.pb";
  std::filesystem::path const workspace = dir / "workspace";
  std::filesystem::create_directories(workspace);

  Discussion const d = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-1"),
          .topic = "Priority round trip",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "ws",
                  .workspace_path = workspace,
                  .is_git_repository = false,
              },
      },
      DiscussionTimestamp(1000));
  DiscussionStore const store(store_file);
  std::string embedded_nul_agent("agent:bad");
  embedded_nul_agent.push_back('\0');
  embedded_nul_agent.append("id");
  std::string embedded_nul_disc("disc:bad");
  embedded_nul_disc.push_back('\0');
  embedded_nul_disc.append("id");
  store.save({d}, {
                      "disc:disc-1",
                      "agent:bad\nid",
                      embedded_nul_agent,
                      "agent:bad\x7fid",
                      "disc:bad\nid",
                      embedded_nul_disc,
                      "disc:bad\x7fid",
                      "agent:agent-2",
                      "disc:disc-1",
                      "malformed",
                      "disc:",
                      "agent:",
                  });

  DiscussionStoreSnapshot const snapshot = store.load_snapshot();
  ASSERT_EQ(snapshot.discussions.size(), 1U);
  EXPECT_EQ(snapshot.discussions[0].id.value(), "disc-1");
  ASSERT_EQ(snapshot.unified_priority_order.size(), 2U);
  EXPECT_EQ(snapshot.unified_priority_order[0], "disc:disc-1");
  EXPECT_EQ(snapshot.unified_priority_order[1], "agent:agent-2");
}

TEST(DiscussionStoreTest, DowngradeSafeV2AndV3PersistenceAndSynthesisValidation) {
  std::filesystem::path const dir = unique_temp_dir("v2_v3_synthesis");
  std::filesystem::path const store_file = dir / "discussions.pb";
  std::filesystem::path const workspace = dir / "workspace";
  std::filesystem::create_directories(workspace);
  DiscussionStore const store(store_file);

  auto read_raw_record = [&]() {
    std::ifstream in(store_file, std::ios::binary);
    std::string const bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    discussion_persistence::DiscussionStoreRecord rec;
    EXPECT_TRUE(rec.ParseFromString(bytes));
    return rec;
  };
  auto write_raw_record = [&](discussion_persistence::DiscussionStoreRecord const& rec) {
    std::string bytes;
    ASSERT_TRUE(rec.SerializeToString(&bytes));
    std::ofstream out(store_file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
  };

  // 1. Iterative-only store MUST write format v2 and omit v3-only fields.
  Discussion iterative = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-iter"),
          .topic = "Iterative downgrade-safe test",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "ws",
                  .workspace_path = workspace,
                  .is_git_repository = false,
              },
          .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(1000));
  DiscussionDispatchPlan const iter_plan = require_value(next_discussion_dispatch(iterative));
  mark_turn_dispatched(iterative, iter_plan, DiscussionTimestamp(1050));
  store.save({iterative});

  discussion_persistence::DiscussionStoreRecord const raw_v2 = read_raw_record();
  EXPECT_EQ(raw_v2.format_version(), DiscussionStore::FORMAT_VERSION_V2);
  ASSERT_EQ(raw_v2.discussions_size(), 1);
  EXPECT_EQ(raw_v2.discussions(0).mode(), discussion_persistence::DISCUSSION_MODE_UNSPECIFIED);
  EXPECT_EQ(raw_v2.discussions(0).manager_provider(),
            discussion_persistence::DISCUSSION_PROVIDER_UNSPECIFIED);
  EXPECT_EQ(raw_v2.discussions(0).active_turns_size(), 0);
  EXPECT_EQ(raw_v2.discussions(0).active_attempt_id(), iter_plan.attempt_id);

  // Loading raw v2 decodes as ITERATIVE with active_turns reconstructed from scalar fields.
  std::vector<Discussion> const loaded_v2 = store.load();
  ASSERT_EQ(loaded_v2.size(), 1U);
  EXPECT_EQ(loaded_v2[0].mode, DiscussionMode::ITERATIVE);
  EXPECT_FALSE(loaded_v2[0].manager_provider.has_value());
  ASSERT_EQ(loaded_v2[0].active_turns.size(), 1U);
  EXPECT_EQ(loaded_v2[0].active_turns[0].attempt_id, iter_plan.attempt_id);
  EXPECT_EQ(loaded_v2[0], iterative);

  // 2. V2 file containing ANY v3-only field/enum MUST be rejected as corrupt.
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v2;
    bad.mutable_discussions(0)->set_mode(discussion_persistence::DISCUSSION_MODE_SYNTHESIS);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v2;
    bad.mutable_discussions(0)->set_manager_provider(
        discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v2;
    auto* const active = bad.mutable_discussions(0)->add_active_turns();
    active->set_attempt_id(1U);
    active->set_provider(discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY);
    active->set_role(discussion_persistence::DISCUSSION_TURN_ROLE_PROPOSER);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v2;
    bad.mutable_discussions(0)->set_resolution_status(
        discussion_persistence::DISCUSSION_RESOLUTION_STATUS_SYNTHESIZED);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v2;
    bad.mutable_discussions(0)->set_active_turn_role(
        discussion_persistence::DISCUSSION_TURN_ROLE_CONTRIBUTOR);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v2;
    bad.mutable_discussions(0)->set_active_turn_role(
        discussion_persistence::DISCUSSION_TURN_ROLE_SYNTHESIZER);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }

  // 3. Saving a store with a SYNTHESIS discussion writes format v3, round-trips parallel
  // active_turns (mirroring index 0 to legacy scalar fields), and round-trips SYNTHESIZED state.
  Discussion synth_working = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-synth-work"),
          .topic = "Parallel fan-out persistence",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "ws",
                  .workspace_path = workspace,
                  .is_git_repository = false,
              },
          .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
          .mode = DiscussionMode::SYNTHESIS,
          .manager_provider = AgentProvider::CODEX,
      },
      DiscussionTimestamp(2000));
  std::vector<DiscussionDispatchPlan> const fanout = next_discussion_dispatches(synth_working);
  ASSERT_EQ(fanout.size(), 2U);
  mark_turns_dispatched(synth_working, fanout, DiscussionTimestamp(2050));

  Discussion synth_done = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-synth-done"),
          .topic = "Synthesized brief persistence",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "ws",
                  .workspace_path = workspace,
                  .is_git_repository = false,
              },
      },
      DiscussionTimestamp(3000));
  std::vector<DiscussionDispatchPlan> const d_fanout = next_discussion_dispatches(synth_done);
  ASSERT_EQ(d_fanout.size(), 2U);
  mark_turns_dispatched(synth_done, d_fanout, DiscussionTimestamp(3010));
  for (std::size_t idx = 0U; idx < d_fanout.size(); ++idx) {
    ParsedDiscussionTurnPayload contrib;
    contrib.verdict = DiscussionTurnVerdict::PROPOSAL;
    contrib.prose = "Independent contributor draft " + std::to_string(idx + 1U);
    ASSERT_TRUE(apply_discussion_turn(synth_done,
                                      DiscussionTurnCommitInput{
                                          .attempt_id = d_fanout[idx].attempt_id,
                                          .provider = d_fanout[idx].provider,
                                          .role = d_fanout[idx].role,
                                          .payload = std::move(contrib),
                                          .stderr_diagnostics = {},
                                          .tool_denial_detected = false,
                                          .dispatched_nudge_sequence = 0U,
                                      },
                                      DiscussionTimestamp(3020 + static_cast<std::int64_t>(idx))));
  }
  std::vector<DiscussionDispatchPlan> const synth_plan = next_discussion_dispatches(synth_done);
  ASSERT_EQ(synth_plan.size(), 1U);
  ASSERT_EQ(synth_plan[0].role, DiscussionTurnRole::SYNTHESIZER);
  mark_turns_dispatched(synth_done, synth_plan, DiscussionTimestamp(3050));
  ParsedDiscussionTurnPayload synth_payload;
  synth_payload.verdict = DiscussionTurnVerdict::PROPOSAL;
  synth_payload.prose = "Synthesized both independent drafts.";
  synth_payload.brief = "Unified synthesis brief";
  synth_payload.points = {
      DiscussionDecisionPoint{
          .id = DecisionPointId("p1"),
          .revision = 1U,
          .title = "Architecture",
          .recommendation = "Parallel fan-out + single manager synthesis",
          .raised_by = AgentProvider::ANTIGRAVITY,
      },
  };
  synth_payload.point_stances = {
      DiscussionPointStance{
          .point_id = DecisionPointId("p1"),
          .revision = 1U,
          .provider = AgentProvider::ANTIGRAVITY,
          .stance = DiscussionPointStanceKind::SUPPORT,
          .rationale = "Combines both drafts cleanly",
      },
  };
  ASSERT_TRUE(apply_discussion_turn(synth_done,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = synth_plan[0].attempt_id,
                                        .provider = synth_plan[0].provider,
                                        .role = synth_plan[0].role,
                                        .payload = std::move(synth_payload),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = 0U,
                                    },
                                    DiscussionTimestamp(3100)));
  ASSERT_EQ(synth_done.resolution_status, DiscussionResolutionStatus::SYNTHESIZED);

  store.save({iterative, synth_working, synth_done});
  discussion_persistence::DiscussionStoreRecord const raw_v3 = read_raw_record();
  EXPECT_EQ(raw_v3.format_version(), DiscussionStore::FORMAT_VERSION_V3);
  ASSERT_EQ(raw_v3.discussions_size(), 3);
  EXPECT_EQ(raw_v3.discussions(1).mode(), discussion_persistence::DISCUSSION_MODE_SYNTHESIS);
  EXPECT_EQ(raw_v3.discussions(1).manager_provider(),
            discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  ASSERT_EQ(raw_v3.discussions(1).active_turns_size(), 2);
  EXPECT_EQ(raw_v3.discussions(1).active_attempt_id(), fanout[0].attempt_id);
  EXPECT_EQ(raw_v3.discussions(2).resolution_status(),
            discussion_persistence::DISCUSSION_RESOLUTION_STATUS_SYNTHESIZED);

  std::vector<Discussion> const loaded_v3 = store.load();
  ASSERT_EQ(loaded_v3.size(), 3U);
  EXPECT_EQ(loaded_v3[0], iterative);
  EXPECT_EQ(loaded_v3[1], synth_working);
  EXPECT_EQ(loaded_v3[2], synth_done);

  // 4. Reject invalid synthesis records on load (VERIFIED on synthesis, forged SYNTHESIZED without
  // required Burst-1 drafts, missing manager, only-manager contributor, mismatched scalar mirror).
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v3;
    bad.mutable_discussions(2)->set_resolution_status(
        discussion_persistence::DISCUSSION_RESOLUTION_STATUS_VERIFIED);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v3;
    bad.mutable_discussions(2)->mutable_turns()->DeleteSubrange(0, 1);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v3;
    bad.mutable_discussions(1)->set_manager_provider(
        discussion_persistence::DISCUSSION_PROVIDER_UNSPECIFIED);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v3;
    bad.mutable_discussions(1)->clear_participants();
    bad.mutable_discussions(1)->add_participants(discussion_persistence::DISCUSSION_PROVIDER_CODEX);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v3;
    bad.mutable_discussions(1)->set_active_attempt_id(999U);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }
}

TEST(DiscussionStoreTest, AutopilotFieldsV3RoundTripAndValidation) {
  std::filesystem::path const dir = unique_temp_dir("autopilot_v3_roundtrip");
  std::filesystem::path const store_file = dir / "discussions.pb";
  std::filesystem::path const workspace = dir / "workspace";
  std::filesystem::create_directories(workspace);
  DiscussionStore const store(store_file);

  auto read_raw_record = [&]() {
    std::ifstream in(store_file, std::ios::binary);
    std::string const bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    discussion_persistence::DiscussionStoreRecord rec;
    EXPECT_TRUE(rec.ParseFromString(bytes));
    return rec;
  };
  auto write_raw_record = [&](discussion_persistence::DiscussionStoreRecord const& rec) {
    std::string bytes;
    ASSERT_TRUE(rec.SerializeToString(&bytes));
    std::ofstream out(store_file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
  };

  Discussion disc = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-auto-store"),
          .topic = "Autopilot persistence",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "ws",
                  .workspace_path = workspace,
                  .is_git_repository = true,
              },
          .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
          .mode = DiscussionMode::ITERATIVE,
          .autopilot_enabled = true,
          .autopilot_implementer_provider = AgentProvider::CODEX,
      },
      DiscussionTimestamp(1000));
  disc.autopilot_handoff_attempted_revision = 3U;

  store.save({disc});
  discussion_persistence::DiscussionStoreRecord const raw_v3 = read_raw_record();
  EXPECT_EQ(raw_v3.format_version(), DiscussionStore::FORMAT_VERSION_V3);
  ASSERT_EQ(raw_v3.discussions_size(), 1);
  EXPECT_TRUE(raw_v3.discussions(0).autopilot_enabled());
  EXPECT_EQ(raw_v3.discussions(0).autopilot_implementer_provider(),
            discussion_persistence::DISCUSSION_PROVIDER_CODEX);
  EXPECT_EQ(raw_v3.discussions(0).autopilot_handoff_attempted_revision(), 3U);

  std::vector<Discussion> const loaded = store.load();
  ASSERT_EQ(loaded.size(), 1U);
  EXPECT_EQ(loaded[0], disc);

  // Reject v2 records carrying any autopilot field.
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v3;
    bad.set_format_version(DiscussionStore::FORMAT_VERSION_V2);
    bad.mutable_discussions(0)->set_mode(discussion_persistence::DISCUSSION_MODE_UNSPECIFIED);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }

  // Reject v3 record whose autopilot_implementer_provider is not an eligible provider.
  {
    discussion_persistence::DiscussionStoreRecord bad = raw_v3;
    bad.mutable_discussions(0)->set_autopilot_implementer_provider(
        discussion_persistence::DISCUSSION_PROVIDER_CLAUDE_CODE);
    write_raw_record(bad);
    EXPECT_THROW(static_cast<void>(store.load()), DiscussionStoreCorruptError);
  }
}

}  // namespace
}  // namespace moe::parent
