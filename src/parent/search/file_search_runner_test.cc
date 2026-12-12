#include "src/parent/search/file_search_runner.h"

#include <gtest/gtest.h>
#include <poll.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

void write_file(std::filesystem::path const& path, std::string_view const content) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out(path);
  out << content;
}

FileSearchRequest make_request(std::uint64_t const id, std::filesystem::path const& root,
                               std::string file_query, bool const file_regex,
                               std::string content_query, bool const content_regex) {
  FileSearchRequest req;
  req.search_id = id;
  req.root_directory = root;
  req.file_query = std::move(file_query);
  req.file_regex = file_regex;
  req.content_query = std::move(content_query);
  req.content_regex = content_regex;
  return req;
}

TEST(FileSearchRunnerTest, SupportsFuzzyRegexContentAndCombinedAndFilters) {
  std::filesystem::path const root =
      test_support::required_environment_path("TEST_TMPDIR") / "file_search_test_repo";
  std::filesystem::remove_all(root);
  write_file(root / "src/alpha_handler.cc", "int foo(bar) { return 42; }\n// alpha\n");
  write_file(root / "src/alpha_notes.md", "foo(bar) in markdown\n");
  write_file(root / "src/beta_handler.cc", "int other() { return 0; }\n");

  // 1. File fuzzy only (exact match filtering + ranking).
  FileSearchResponse const fuzzy =
      execute_file_search(make_request(1, root, "alphah", false, "", false));
  ASSERT_FALSE(fuzzy.error.has_value()) << fuzzy.error.value_or("");
  ASSERT_EQ(fuzzy.items.size(), 1U);
  EXPECT_EQ(fuzzy.items[0].relative_path, "src/alpha_handler.cc");

  FileSearchResponse const fuzzy_ranked =
      execute_file_search(make_request(10, root, "ahand", false, "", false));
  ASSERT_FALSE(fuzzy_ranked.error.has_value()) << fuzzy_ranked.error.value_or("");
  ASSERT_FALSE(fuzzy_ranked.items.empty());
  EXPECT_EQ(fuzzy_ranked.items[0].relative_path, "src/alpha_handler.cc");

  // 2. File regex only.
  FileSearchResponse const regex_file =
      execute_file_search(make_request(2, root, R"(\.cc$)", true, "", false));
  ASSERT_FALSE(regex_file.error.has_value());
  EXPECT_EQ(regex_file.items.size(), 2U);

  // 3. Content literal with regex metacharacters "foo(bar)" works without escaping!
  FileSearchResponse const content_lit =
      execute_file_search(make_request(3, root, "", false, "foo(bar)", false));
  ASSERT_FALSE(content_lit.error.has_value());
  EXPECT_EQ(content_lit.items.size(), 2U);
  EXPECT_EQ(content_lit.items[0].first_line, 1);

  // 4. Combined File regex AND Content regex.
  FileSearchResponse const combined =
      execute_file_search(make_request(4, root, R"(\.cc$)", true, R"(return\s+42)", true));
  ASSERT_FALSE(combined.error.has_value());
  ASSERT_EQ(combined.items.size(), 1U);
  EXPECT_EQ(combined.items[0].relative_path, "src/alpha_handler.cc");
  EXPECT_EQ(combined.items[0].match_count, 1);

  // 5. Invalid content regex surfaces a clear error.
  FileSearchResponse const bad_regex =
      execute_file_search(make_request(5, root, "", false, "[unclosed", true));
  EXPECT_TRUE(bad_regex.error.has_value());
}

TEST(FileSearchRunnerTest, CapsPerFileMatchesAndSupportsRapidAsyncCancellation) {
  std::filesystem::path const root =
      test_support::required_environment_path("TEST_TMPDIR") / "file_search_cap_repo";
  std::filesystem::remove_all(root);
  std::string many_lines;
  for (int i = 0; i < 120; ++i) {
    many_lines.append("needle_line_" + std::to_string(i) + "\n");
  }
  write_file(root / "many.txt", many_lines);

  FileSearchResponse const capped =
      execute_file_search(make_request(1, root, "", false, "needle_line_", false));
  ASSERT_FALSE(capped.error.has_value()) << capped.error.value_or("");
  ASSERT_EQ(capped.items.size(), 50U);
  EXPECT_EQ(capped.items[0].first_line, 1);
  EXPECT_EQ(capped.items[1].first_line, 2);
  EXPECT_EQ(capped.items[0].match_count, 50);
  EXPECT_EQ(capped.all_matched_paths, (std::vector<std::string>{"many.txt"}));

  // Rapidly start multiple searches on AsyncFileSearchRunner; only the final search result
  // should be delivered without blocking or deadlocking.
  AsyncFileSearchRunner runner;
  for (std::uint64_t id = 1U; id <= 8U; ++id) {
    runner.start_search(make_request(id, root, "many", false, "needle_line_", false));
  }
  std::optional<FileSearchResponse> final_response;
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < deadline && !final_response.has_value()) {
    pollfd pfd{.fd = runner.notification_descriptor().value(), .events = POLLIN, .revents = 0};
    if (::poll(&pfd, 1, 50) > 0) {
      final_response = runner.take_completed_response();
    }
  }
  if (!final_response.has_value()) {
    FAIL() << "expected completed file search response";
    return;
  }
  EXPECT_EQ(final_response->search_id, 8U);
  EXPECT_EQ(final_response->items.size(), 50U);
}

TEST(FileSearchRunnerTest, ReadsBoundedFilePreviewCenteredAroundTargetLine) {
  std::filesystem::path const root =
      test_support::required_environment_path("TEST_TMPDIR") / "file_search_preview_repo";
  std::filesystem::remove_all(root);
  std::string content;
  for (int i = 1; i <= 100; ++i) {
    content.append("line_" + std::to_string(i) + "\n");
  }
  write_file(root / "sample.cc", content);

  FilePreviewResponse const centered = read_file_preview(FilePreviewRequest{
      .file_path = root / "sample.cc",
      .target_line = 50,
      .context_lines = 5,
  });
  ASSERT_FALSE(centered.error.has_value()) << centered.error.value_or("");
  EXPECT_EQ(centered.start_line, 45);
  EXPECT_EQ(centered.highlight_line, 50);
  ASSERT_EQ(centered.lines.size(), 11U);
  EXPECT_EQ(centered.lines.front(), "line_45");
  EXPECT_EQ(centered.lines[5], "line_50");
  EXPECT_EQ(centered.lines.back(), "line_55");

  FilePreviewResponse const from_top = read_file_preview(FilePreviewRequest{
      .file_path = root / "sample.cc",
      .target_line = 0,
      .context_lines = 5,
  });
  ASSERT_FALSE(from_top.error.has_value());
  EXPECT_EQ(from_top.start_line, 1);
  EXPECT_EQ(from_top.highlight_line, 0);
  ASSERT_EQ(from_top.lines.size(), 10U);
  EXPECT_EQ(from_top.lines.front(), "line_1");

  // Binary file returns a clear preview error instead of garbage bytes.
  write_file(root / "blob.bin", std::string_view("abc\0def", 7));
  FilePreviewResponse const binary = read_file_preview(FilePreviewRequest{
      .file_path = root / "blob.bin",
      .target_line = 1,
      .context_lines = 5,
  });
  EXPECT_TRUE(binary.error.has_value());
  EXPECT_TRUE(binary.lines.empty());
}

TEST(FileSearchRunnerTest, PrefiltersFilenamesBeforeContentSearchIncludingDashedNames) {
  std::filesystem::path const root =
      test_support::required_environment_path("TEST_TMPDIR") / "file_search_prefilter_repo";
  std::filesystem::remove_all(root);
  for (int i = 0; i < 40; ++i) {
    write_file(root / ("noise/file_" + std::to_string(i) + ".txt"),
               "common_token\ncommon_token\ncommon_token\n");
  }
  write_file(root / "-dashed_target.cc", "int hit() { return common_token; }\n");

  FileSearchResponse const fuzzy_combined =
      execute_file_search(make_request(1, root, "dashed_target", false, "common_token", false));
  ASSERT_FALSE(fuzzy_combined.error.has_value()) << fuzzy_combined.error.value_or("");
  ASSERT_EQ(fuzzy_combined.items.size(), 1U);
  EXPECT_EQ(fuzzy_combined.items[0].relative_path, "-dashed_target.cc");
  EXPECT_EQ(fuzzy_combined.items[0].first_line, 1);

  FileSearchResponse const regex_combined =
      execute_file_search(make_request(2, root, R"(target\.cc$)", true, "common_token", false));
  ASSERT_FALSE(regex_combined.error.has_value()) << regex_combined.error.value_or("");
  ASSERT_EQ(regex_combined.items.size(), 1U);
  EXPECT_EQ(regex_combined.items[0].relative_path, "-dashed_target.cc");

  FileSearchResponse const zero_file_matches =
      execute_file_search(make_request(3, root, "no_such_file_xyz", false, "common_token", false));
  ASSERT_FALSE(zero_file_matches.error.has_value()) << zero_file_matches.error.value_or("");
  EXPECT_TRUE(zero_file_matches.items.empty());
}

}  // namespace
}  // namespace moe::parent
