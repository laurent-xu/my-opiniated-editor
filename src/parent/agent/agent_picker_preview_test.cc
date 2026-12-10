#include "src/parent/agent/agent_picker_preview.h"

#include <gtest/gtest.h>

#include <optional>
#include <stdexcept>
#include <string>

#include "src/parent/pane/pane_id.h"

namespace moe::parent {
namespace {

AgentSession make_session(AgentSessionState const state) {
  std::optional<PaneId> const pane = PaneId::from_value(3U);
  if (!pane.has_value()) {
    throw std::logic_error("invalid test pane id");
  }
  return AgentSession{
      .id = AgentSessionId("sess-1"),
      .provider = AgentProvider::CODEX,
      .provider_session_id = std::nullopt,
      .location =
          AgentSessionLocation{
              .tray_key = "anonymous:1",
              .tray_label = "tray 1",
              .workspace_path = "/tmp",
              .pane_id = *pane,
          },
      .state = state,
      .needs_action_reason = std::nullopt,
      .archive_reason = std::nullopt,
      .resume_failure_reason = std::nullopt,
      .state_entered_at = AgentSessionTimestamp(1000),
      .last_activity_at = AgentSessionTimestamp(2000),
      .prompt_snippet = std::string("fix tests"),
  };
}

TEST(AgentPickerPreviewTest, RendersEmptyWhenRegionHasNoArea) {
  EXPECT_TRUE(
      render_agent_picker_preview_surface(
          {.region = {.rows = 0, .cols = 80}, .session = nullptr, .pane_preview = std::nullopt})
          .empty());
  EXPECT_TRUE(
      render_agent_picker_preview_surface(
          {.region = {.rows = 10, .cols = 0}, .session = nullptr, .pane_preview = std::nullopt})
          .empty());
}

TEST(AgentPickerPreviewTest, RendersArchivedAndClosedPanePlaceholders) {
  AgentSession const archived = make_session(AgentSessionState::ARCHIVED);
  std::string const archived_out = render_agent_picker_preview_surface(
      {.region = {.rows = 8, .cols = 80}, .session = &archived, .pane_preview = "ignored"});
  EXPECT_NE(archived_out.find("Codex | tray 1 (archived - no live pane)"), std::string::npos);
  EXPECT_EQ(archived_out.find("ignored"), std::string::npos);

  AgentSession const active = make_session(AgentSessionState::WORKING);
  std::string const closed_out = render_agent_picker_preview_surface(
      {.region = {.rows = 8, .cols = 80}, .session = &active, .pane_preview = std::nullopt});
  EXPECT_NE(closed_out.find("Codex | tray 1 (pane closed)"), std::string::npos);
}

TEST(AgentPickerPreviewTest, RendersLivePanePreviewWithHeaderAndPromptSnippet) {
  AgentSession const active = make_session(AgentSessionState::UNREAD_FINISHED);
  std::string const rendered = render_agent_picker_preview_surface(
      {.region = {.rows = 8, .cols = 100}, .session = &active, .pane_preview = "LIVE_TERMINAL"});
  EXPECT_NE(rendered.find("LIVE_TERMINAL"), std::string::npos);
  EXPECT_NE(rendered.find("Preview: Codex | Unread | tray 1 | pane 3 | fix tests"),
            std::string::npos);
}

}  // namespace
}  // namespace moe::parent
