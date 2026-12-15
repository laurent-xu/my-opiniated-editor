#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_reducer.h"
#include "src/parent/workspace_parent_wire.h"

namespace {

using moe::parent::AgentProvider;
using moe::parent::AgentSessionState;
using moe::parent::Discussion;
using moe::parent::DiscussionCreateRequest;
using moe::parent::DiscussionDecisionsPageRequest;
using moe::parent::DiscussionId;
using moe::parent::DiscussionLocation;
using moe::parent::DiscussionResolutionStatus;
using moe::parent::DiscussionTimestamp;
using moe::parent::DiscussionUserDecision;

std::size_t parse_size(std::string_view const raw, std::size_t const fallback) {
  if (raw.empty()) {
    return fallback;
  }
  std::size_t value = 0U;
  auto const [ptr, ec] = std::from_chars(raw.data(), raw.data() + raw.size(), value);
  if (ec != std::errc{} || ptr != raw.data() + raw.size()) {
    return fallback;
  }
  return value;
}

std::string repeat_pattern(std::string_view const unit, std::size_t const total_bytes) {
  std::string out;
  out.reserve(total_bytes + unit.size());
  while (out.size() < total_bytes) {
    out.append(unit);
  }
  if (out.size() > total_bytes) {
    out.resize(total_bytes);
  }
  return out;
}

struct ScenarioSpec {
  Discussion discussion;
  std::size_t default_page_max_bytes = static_cast<std::size_t>(60U) * 1024U;
};

std::optional<ScenarioSpec> build_scenario(std::string_view const name) {
  Discussion disc = moe::parent::create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("d1"),
          .topic = "End-to-end serializer pagination",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "ws",
                  .workspace_path = std::filesystem::path("/tmp/moe-wire-bridge"),
                  .is_git_repository = true,
              },
          .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
          .mode = moe::parent::DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(1000));
  disc.state = AgentSessionState::NEEDS_ACTION;
  disc.resolution_status = DiscussionResolutionStatus::NEEDS_USER_DECISION;
  disc.summary_revision = 7U;
  disc.current_brief = "End-to-end serializer pagination brief.";

  if (name == "oversized_all") {
    // 90 KiB question -> recommendation@0 (90 KiB rec) -> option@0 (90 KiB UTF-8 opt 0) -> opt 1!
    std::string const q = "Q_START:" + repeat_pattern("q0123456789", 89984U) + ":Q_END_X";
    std::string const rec = "R_START:" + repeat_pattern("r0123456789", 89984U) + ":R_END_X";
    std::string const opt0 = "O0_START:" + repeat_pattern("alpha-\xc3\xa9-", 89982U) + ":O0_END";
    disc.batched_user_decisions = {
        DiscussionUserDecision{
            .id = "u-big",
            .question = q,
            .options = {opt0, "FALLBACK_SHORT_OPTION"},
            .recommendation = rec,
        },
    };
    return ScenarioSpec{
        .discussion = std::move(disc),
        .default_page_max_bytes = static_cast<std::size_t>(60U) * 1024U,
    };
  }
  if (name == "header_then_option") {
    // Full question + full recommendation fits, first option alone exceeds page -> emits
    // header-only with nextField="option", nextByteOffset=0!
    std::string const big_opt = "HDR_OPT:" + repeat_pattern("opt0123456", 62000U) + ":END";
    disc.batched_user_decisions = {
        DiscussionUserDecision{
            .id = "u-hdr",
            .question = "Which architecture should win?",
            .options = {big_opt, "Keep existing"},
            .recommendation = "Choose the simpler architecture.",
        },
    };
    return ScenarioSpec{
        .discussion = std::move(disc),
        .default_page_max_bytes = static_cast<std::size_t>(60U) * 1024U,
    };
  }
  if (name == "question_then_rec_then_option") {
    // Full question fits, oversized recommendation exceeds page -> emits question-only with
    // nextField="recommendation", nextByteOffset=0 -> rec chunks -> nextField="option",
    // nextByteOffset=0 -> options!
    std::string const big_rec = "QRO_REC:" + repeat_pattern("rec0123456", 62000U) + ":END";
    disc.batched_user_decisions = {
        DiscussionUserDecision{
            .id = "u-qro",
            .question = "Pick rollout strategy?",
            .options = {"Rollout Alpha", "Rollout Beta"},
            .recommendation = big_rec,
        },
    };
    return ScenarioSpec{
        .discussion = std::move(disc),
        .default_page_max_bytes = static_cast<std::size_t>(60U) * 1024U,
    };
  }
  if (name == "question_then_option_no_rec") {
    // Oversized question with empty recommendation -> finishes question chunk and transitions
    // directly to nextField="option", nextByteOffset=0!
    std::string const big_q = "QO_START:" + repeat_pattern("qno0123456", 89980U) + ":QO_END";
    disc.batched_user_decisions = {
        DiscussionUserDecision{
            .id = "u-qo",
            .question = big_q,
            .options = {"Keep strict", "Relax slightly"},
            .recommendation = "",
        },
    };
    return ScenarioSpec{
        .discussion = std::move(disc),
        .default_page_max_bytes = static_cast<std::size_t>(60U) * 1024U,
    };
  }
  return std::nullopt;
}

void print_json_escaped(std::string_view const text) {
  std::cout << '"';
  for (unsigned char const ch : text) {
    switch (ch) {
      case '"':
        std::cout << "\\\"";
        break;
      case '\\':
        std::cout << "\\\\";
        break;
      case '\n':
        std::cout << "\\n";
        break;
      case '\r':
        std::cout << "\\r";
        break;
      case '\t':
        std::cout << "\\t";
        break;
      default:
        std::cout << static_cast<char>(ch);
        break;
    }
  }
  std::cout << '"';
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "usage: dump_discussion_wire_pagination <meta|detail|page> <scenario> [...]\n";
    return 2;
  }
  std::string_view const mode(argv[1]);
  std::string_view const scenario_name(argv[2]);
  std::optional<ScenarioSpec> const spec = build_scenario(scenario_name);
  if (!spec.has_value()) {
    std::cerr << "unknown scenario: " << scenario_name << '\n';
    return 2;
  }

  if (mode == "meta") {
    Discussion const& d = spec->discussion;
    DiscussionUserDecision const& dec = d.batched_user_decisions.front();
    std::cout << R"({"discussionId":)";
    print_json_escaped(d.id.value());
    std::cout << R"(,"summaryRevision":)" << d.summary_revision << R"(,"decisionId":)";
    print_json_escaped(dec.id);
    std::cout << R"(,"question":)";
    print_json_escaped(dec.question);
    std::cout << R"(,"recommendation":)";
    print_json_escaped(dec.recommendation);
    std::cout << R"(,"options":[)";
    for (std::size_t i = 0U; i < dec.options.size(); ++i) {
      if (i > 0U) {
        std::cout << ',';
      }
      print_json_escaped(dec.options[i]);
    }
    std::cout << R"(],"optionTokens":[)";
    for (std::size_t i = 0U; i < dec.options.size(); ++i) {
      if (i > 0U) {
        std::cout << ',';
      }
      print_json_escaped(moe::parent::discussion_option_token(dec.options[i]));
    }
    std::cout << "]}\n";
    return 0;
  }

  if (mode == "detail") {
    std::size_t const max_bytes = argc >= 4 ? parse_size(argv[3], spec->default_page_max_bytes)
                                            : spec->default_page_max_bytes;
    std::optional<std::string> const serialized = moe::parent::serialize_discussion_detail_event(
        spec->discussion, std::nullopt, false, max_bytes);
    if (!serialized.has_value()) {
      std::cerr << "failed to serialize discussion detail\n";
      return 1;
    }
    std::cout << *serialized << '\n';
    return 0;
  }

  if (mode == "page") {
    if (argc < 9) {
      std::cerr << "usage: dump_discussion_wire_pagination page <scenario> <req_id> <from_index> "
                   "<from_option_index> <from_field> <from_byte_offset> <expected_revision> "
                   "[max_bytes]\n";
      return 2;
    }
    std::size_t const max_bytes = argc >= 10 ? parse_size(argv[9], spec->default_page_max_bytes)
                                             : spec->default_page_max_bytes;
    DiscussionDecisionsPageRequest const req{
        .from_index = parse_size(argv[4], 0U),
        .from_option_index = parse_size(argv[5], 0U),
        .from_field = std::string_view(argv[6]),
        .from_byte_offset = parse_size(argv[7], 0U),
        .max_decisions = 10U,
        .request_id = std::string_view(argv[3]),
        .max_bytes = max_bytes,
        .expected_summary_revision = parse_size(argv[8], 0U),
    };
    std::optional<std::string> const serialized =
        moe::parent::serialize_discussion_decisions_page_event(spec->discussion, req);
    if (!serialized.has_value()) {
      std::cerr << "failed to serialize decisions page\n";
      return 1;
    }
    std::cout << *serialized << '\n';
    return 0;
  }

  std::cerr << "unknown mode: " << mode << '\n';
  return 2;
}
