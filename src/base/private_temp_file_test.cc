#include "src/base/private_temp_file.h"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace moe::base {
namespace {

TEST(PrivateTempFileTest, CreatesOwnerOnlyDirectoryAndFileWithExactContents) {
  char const* const tmp = std::getenv("TEST_TMPDIR");
  std::filesystem::path const root = (tmp != nullptr && tmp[0] != '\0')
                                         ? std::filesystem::path(tmp)
                                         : std::filesystem::temp_directory_path();
  std::filesystem::path const dir = root / "moe_private_temp_file_test";
  std::error_code ignored;
  std::filesystem::remove_all(dir, ignored);

  std::filesystem::path const created = create_private_temp_file(dir, "sample-", "hello world");

  struct stat dir_info{};
  ASSERT_EQ(::stat(dir.c_str(), &dir_info), 0);
  EXPECT_EQ(dir_info.st_mode & 0777, 0700);
  EXPECT_TRUE(is_user_owned_directory(dir));

  struct stat file_info{};
  ASSERT_EQ(::stat(created.c_str(), &file_info), 0);
  EXPECT_EQ(file_info.st_mode & 0777, 0600);

  std::ifstream input(created, std::ios::binary);
  std::string const contents((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());
  EXPECT_EQ(contents, "hello world");

  std::filesystem::remove_all(dir, ignored);
}

TEST(PrivateTempFileTest, DefaultDirectoryIsAlwaysAbsolute) {
  EXPECT_TRUE(default_user_private_directory("moe-test").is_absolute());
}

TEST(PrivateTempFileTest, RejectsRelativeAndNonPrivatePreExistingDirectoriesWithoutMutatingMode) {
  EXPECT_THROW(static_cast<void>(create_private_temp_file("relative/scratch", "p-", "x")),
               std::invalid_argument);

  char const* const tmp = std::getenv("TEST_TMPDIR");
  std::filesystem::path const root = (tmp != nullptr && tmp[0] != '\0')
                                         ? std::filesystem::path(tmp)
                                         : std::filesystem::temp_directory_path();
  std::filesystem::path const shared_dir = root / "moe_private_temp_file_shared_0755";
  std::error_code ignored;
  std::filesystem::remove_all(shared_dir, ignored);
  std::filesystem::create_directories(shared_dir);
  ASSERT_EQ(::chmod(shared_dir.c_str(), 0755), 0);

  EXPECT_THROW(static_cast<void>(create_private_temp_file(shared_dir, "p-", "x")),
               std::runtime_error);
  struct stat after_info{};
  ASSERT_EQ(::stat(shared_dir.c_str(), &after_info), 0);
  EXPECT_EQ(after_info.st_mode & 0777, 0755);

  ASSERT_EQ(::chmod(shared_dir.c_str(), 0700), 0);
  std::filesystem::path const ok = create_private_temp_file(shared_dir, "p-", "secret");
  EXPECT_TRUE(std::filesystem::exists(ok));

  EXPECT_TRUE(is_path_within_directory("/tmp/repo", "/tmp/repo"));
  EXPECT_TRUE(is_path_within_directory("/tmp/repo/sub/file", "/tmp/repo"));
  EXPECT_TRUE(is_path_within_directory("/tmp/repo/../repo/sub", "/tmp/repo"));
  EXPECT_FALSE(is_path_within_directory("/tmp/repo_other/sub", "/tmp/repo"));

  std::filesystem::remove_all(shared_dir, ignored);
}

}  // namespace
}  // namespace moe::base
