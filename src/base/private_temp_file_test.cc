#include "src/base/private_temp_file.h"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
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

}  // namespace
}  // namespace moe::base
