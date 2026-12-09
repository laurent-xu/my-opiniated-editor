#include "src/parent/agent/osc_program_status_parser.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace moe::parent {
namespace {

TEST(OscProgramStatusParserTest, ParsesSingleAndMultipleSequencesWithStAndBel) {
  OscProgramStatusParser parser;
  std::vector<OscProgramStatusEvent> const events = parser.feed(
      "normal output\x1b]7501;state=blocked:kind=permission:app=antigravity:msg=VHJ1c3Q=\x1b\\"
      "more text\x1b]7501;state=working:app=antigravity\x07"
      "\x1b]7501;state=blocked:kind=question:app=antigravity\x1b\\"
      "\x1b]7501;state=done:app=antigravity\x1b\\"
      "\x1b]7501;state=idle:app=antigravity\x07");

  ASSERT_EQ(events.size(), 5U);
  EXPECT_EQ(events[0], (OscProgramStatusEvent{
                           .state = OscProgramState::BLOCKED,
                           .blocked_kind = OscBlockedKind::PERMISSION,
                           .app = "antigravity",
                       }));
  EXPECT_EQ(events[1], (OscProgramStatusEvent{
                           .state = OscProgramState::WORKING,
                           .blocked_kind = std::nullopt,
                           .app = "antigravity",
                       }));
  EXPECT_EQ(events[2], (OscProgramStatusEvent{
                           .state = OscProgramState::BLOCKED,
                           .blocked_kind = OscBlockedKind::QUESTION,
                           .app = "antigravity",
                       }));
  EXPECT_EQ(events[3], (OscProgramStatusEvent{
                           .state = OscProgramState::DONE,
                           .blocked_kind = std::nullopt,
                           .app = "antigravity",
                       }));
  EXPECT_EQ(events[4], (OscProgramStatusEvent{
                           .state = OscProgramState::IDLE,
                           .blocked_kind = std::nullopt,
                           .app = "antigravity",
                       }));
}

TEST(OscProgramStatusParserTest, ReassemblesSplitChunksAndIgnoresMalformedOrOtherOscs) {
  OscProgramStatusParser parser;
  // Ignore unrelated OSC sequences (e.g. OSC 9 / OSC 11).
  EXPECT_TRUE(parser.feed("\x1b]9;ready\x07\x1b]11;?\x1b\\").empty());

  // Split right inside prefix, payload, and ST terminator across chunks.
  EXPECT_TRUE(parser.feed("abc\x1b").empty());
  EXPECT_TRUE(parser.feed("]75").empty());
  EXPECT_TRUE(parser.feed("01;state=blocked:").empty());
  EXPECT_TRUE(parser.feed("kind=auth:app=Antigravity\x1b").empty());
  std::vector<OscProgramStatusEvent> const events = parser.feed("\\tail");
  ASSERT_EQ(events.size(), 1U);
  EXPECT_EQ(events[0], (OscProgramStatusEvent{
                           .state = OscProgramState::BLOCKED,
                           .blocked_kind = OscBlockedKind::AUTH,
                           .app = "antigravity",
                       }));

  // Unknown state is ignored; oversized unterminated OSC recovers cleanly.
  EXPECT_TRUE(parser.feed("\x1b]7501;state=unknown\x07").empty());
  std::string huge("\x1b]7501;");
  huge.append(5000U, 'a');
  EXPECT_TRUE(parser.feed(huge).empty());
  std::vector<OscProgramStatusEvent> const after = parser.feed("\x1b]7501;state=error\x07");
  ASSERT_EQ(after.size(), 1U);
  EXPECT_EQ(after[0].state, OscProgramState::ERROR);
}

}  // namespace
}  // namespace moe::parent
