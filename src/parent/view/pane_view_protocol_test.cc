#include "src/parent/view/pane_view_protocol.h"

#include <optional>
#include <stdexcept>
#include <string>
#include <variant>

#include "gtest/gtest.h"

namespace {

moe::parent::PaneId pane_id(std::uint64_t const value) {
  std::optional<moe::parent::PaneId> const result = moe::parent::PaneId::from_value(value);
  if (!result.has_value()) {
    throw std::logic_error("test pane id must be nonzero");
  }
  return *result;
}

TEST(PaneViewProtocolTest, RoundTripsRawPaneOutputAcrossPartialReads) {
  std::string const bytes("one\0two\xff", 8);
  std::string frame = moe::parent::encode_pane_view_frame(moe::parent::PaneViewOutput{
      .tray_key = "anonymous:1", .pane_id = pane_id(7), .bytes = bytes});
  std::string buffer = frame.substr(0, 5);
  EXPECT_FALSE(moe::parent::decode_pane_view_frame(buffer).has_value());

  buffer.append(frame.substr(5));
  std::optional<moe::parent::PaneViewMessage> const decoded =
      moe::parent::decode_pane_view_frame(buffer);

  if (!decoded.has_value()) {
    FAIL() << "pane output was not decoded";
    return;
  }
  auto const& output = std::get<moe::parent::PaneViewOutput>(decoded.value());
  EXPECT_EQ(output.tray_key, "anonymous:1");
  EXPECT_EQ(output.pane_id, pane_id(7));
  EXPECT_EQ(output.bytes, bytes);
  EXPECT_TRUE(buffer.empty());
}

TEST(PaneViewProtocolTest, RoundTripsRawPaneInputAcrossPartialReads) {
  std::string const bytes("one\0two\xff", 8);
  std::string frame = moe::parent::encode_pane_view_frame(
      moe::parent::PaneViewInput{.tray_key = "anonymous:1", .pane_id = pane_id(7), .bytes = bytes});
  std::string buffer = frame.substr(0, 5);
  EXPECT_FALSE(moe::parent::decode_pane_view_frame(buffer).has_value());

  buffer.append(frame.substr(5));
  std::optional<moe::parent::PaneViewMessage> const decoded =
      moe::parent::decode_pane_view_frame(buffer);

  if (!decoded.has_value()) {
    FAIL() << "pane input was not decoded";
    return;
  }
  auto const& input = std::get<moe::parent::PaneViewInput>(decoded.value());
  EXPECT_EQ(input.tray_key, "anonymous:1");
  EXPECT_EQ(input.pane_id, pane_id(7));
  EXPECT_EQ(input.bytes, bytes);
  EXPECT_TRUE(buffer.empty());
}

TEST(PaneViewProtocolTest, BrowserResizePayloadUsesTheSamePaneIdentity) {
  moe::parent::PaneViewOutput const output{
      .tray_key = "worktree:/tmp/repo",
      .pane_id = pane_id(42),
      .bytes = std::string(8, '\0'),
  };
  std::string payload = moe::parent::encode_pane_output_payload(output);
  payload.resize(payload.size() - output.bytes.size());
  payload.push_back('\0');
  payload.push_back('\0');
  payload.push_back('\0');
  payload.push_back('\x18');
  payload.push_back('\0');
  payload.push_back('\0');
  payload.push_back('\0');
  payload.push_back('\x50');

  std::optional<moe::parent::PaneViewResize> const resize =
      moe::parent::decode_pane_resize_payload(payload);

  if (!resize.has_value()) {
    FAIL() << "pane resize was not decoded";
    return;
  }
  EXPECT_EQ(resize.value().tray_key, output.tray_key);
  EXPECT_EQ(resize.value().pane_id, output.pane_id);
  EXPECT_EQ(resize.value().size.rows, 24);
  EXPECT_EQ(resize.value().size.cols, 80);
}

TEST(PaneViewProtocolTest, RoundTripsSyncRequestsForAllAndTargetedPanes) {
  std::string all_buffer = moe::parent::encode_pane_view_frame(moe::parent::PaneViewSyncRequest{});
  std::optional<moe::parent::PaneViewMessage> const decoded_all =
      moe::parent::decode_pane_view_frame(all_buffer);
  if (!decoded_all.has_value()) {
    FAIL() << "all-pane sync request was not decoded";
    return;
  }
  auto const& sync_all = std::get<moe::parent::PaneViewSyncRequest>(decoded_all.value());
  EXPECT_FALSE(sync_all.tray_key.has_value());
  EXPECT_FALSE(sync_all.pane_id.has_value());
  EXPECT_TRUE(all_buffer.empty());

  std::string targeted_buffer = moe::parent::encode_pane_view_frame(
      moe::parent::PaneViewSyncRequest{.tray_key = "anonymous:2", .pane_id = pane_id(5)});
  std::optional<moe::parent::PaneViewMessage> const decoded_targeted =
      moe::parent::decode_pane_view_frame(targeted_buffer);
  if (!decoded_targeted.has_value()) {
    FAIL() << "targeted pane sync request was not decoded";
    return;
  }
  auto const& sync_targeted = std::get<moe::parent::PaneViewSyncRequest>(decoded_targeted.value());
  EXPECT_EQ(sync_targeted.tray_key, "anonymous:2");
  EXPECT_EQ(sync_targeted.pane_id, pane_id(5));
  EXPECT_TRUE(targeted_buffer.empty());
}

TEST(PaneViewProtocolTest, RoundTripsParentInputCommands) {
  std::string buffer = moe::parent::encode_pane_view_frame(
      moe::parent::PaneViewCommand{.command = moe::parent::ToggleWorktreeOverlayCommand{}});
  std::optional<moe::parent::PaneViewMessage> const decoded =
      moe::parent::decode_pane_view_frame(buffer);
  if (!decoded.has_value()) {
    FAIL() << "pane view command was not decoded";
    return;
  }
  auto const& command = std::get<moe::parent::PaneViewCommand>(decoded.value());
  EXPECT_TRUE(std::holds_alternative<moe::parent::ToggleWorktreeOverlayCommand>(command.command));
  EXPECT_TRUE(buffer.empty());
}

TEST(PaneViewProtocolTest, RoundTripsAgentActionMessages) {
  std::string buffer = moe::parent::encode_pane_view_frame(
      moe::parent::PaneViewAgentAction{.payload = R"({"action":"toggleSidePane"})"});
  std::optional<moe::parent::PaneViewMessage> const decoded =
      moe::parent::decode_pane_view_frame(buffer);
  if (!decoded.has_value()) {
    FAIL() << "pane view agent action was not decoded";
    return;
  }
  auto const& action = std::get<moe::parent::PaneViewAgentAction>(decoded.value());
  EXPECT_EQ(action.payload, R"({"action":"toggleSidePane"})");
  EXPECT_TRUE(buffer.empty());
}

TEST(PaneViewProtocolTest, RoundTripsDiscussionActionMessages) {
  std::string buffer = moe::parent::encode_pane_view_frame(
      moe::parent::PaneViewDiscussionAction{.payload = R"({"action":"open","discussionId":"d1"})"});
  std::optional<moe::parent::PaneViewMessage> const decoded =
      moe::parent::decode_pane_view_frame(buffer);
  if (!decoded.has_value()) {
    FAIL() << "pane view discussion action was not decoded";
    return;
  }
  auto const& action = std::get<moe::parent::PaneViewDiscussionAction>(decoded.value());
  EXPECT_EQ(action.payload, R"({"action":"open","discussionId":"d1"})");
  EXPECT_TRUE(buffer.empty());
}

TEST(PaneViewProtocolTest, RoundTripsPaneFocusMessagesAndRejectsTrailingBytes) {
  std::string buffer = moe::parent::encode_pane_view_frame(
      moe::parent::PaneViewFocus{.tray_key = "anonymous:1", .pane_id = pane_id(3)});
  std::optional<moe::parent::PaneViewMessage> const decoded =
      moe::parent::decode_pane_view_frame(buffer);
  if (!decoded.has_value()) {
    FAIL() << "pane view focus was not decoded";
    return;
  }
  auto const& focus = std::get<moe::parent::PaneViewFocus>(decoded.value());
  EXPECT_EQ(focus.tray_key, "anonymous:1");
  EXPECT_EQ(focus.pane_id, pane_id(3));
  EXPECT_TRUE(buffer.empty());

  std::string const valid_payload = moe::parent::encode_pane_output_payload(
      {.tray_key = "anonymous:1", .pane_id = pane_id(3), .bytes = ""});
  EXPECT_TRUE(moe::parent::decode_pane_focus_payload(valid_payload).has_value());
  EXPECT_FALSE(moe::parent::decode_pane_focus_payload(valid_payload + "x").has_value());
  EXPECT_FALSE(moe::parent::decode_pane_focus_payload("short").has_value());
}

}  // namespace
