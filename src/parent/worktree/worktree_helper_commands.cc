#include "src/parent/worktree/worktree_helper_commands.h"

#include <cstddef>
#include <exception>
#include <filesystem>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "src/parent/worktree/provision/worktree_provision_request.h"
#include "src/parent/worktree/provision/worktree_provision_result.h"
#include "src/parent/worktree/provision/worktree_provisioner.h"
#include "src/parent/worktree/registration/repository_registration_request.h"
#include "src/parent/worktree/registration/worktree_repository_registrar.h"

namespace moe::parent {

int run_worktree_repository_registration_command(std::span<char* const> const arguments,
                                                 WorktreeCommandStreams const& streams) {
  constexpr char const* USAGE =
      "usage: workspace_parent --register-worktree-repository "
      "<registry-path> <repository-root> [clone-url] [--nickname <name>]\n";

  std::vector<std::string_view> positional;
  std::optional<std::string> nickname;
  for (std::size_t index = 2U; index < arguments.size(); ++index) {
    std::string_view const arg(arguments[index]);
    if (arg == "--nickname") {
      if (index + 1U >= arguments.size()) {
        streams.error_output << USAGE;
        return 2;
      }
      ++index;
      nickname = std::string(arguments[index]);
    } else {
      positional.push_back(arg);
    }
  }

  if (positional.size() != 2U && positional.size() != 3U) {
    streams.error_output << USAGE;
    return 2;
  }

  RepositoryRegistrationRequest request{
      .repository_root = std::filesystem::path(positional[1]),
      .clone_url = std::nullopt,
      .registry_path = std::filesystem::path(positional[0]),
      .nickname = std::move(nickname),
  };
  if (positional.size() == 3U) {
    request.clone_url = std::string(positional[2]);
  }

  try {
    WorktreeRepositoryRegistrar(configured_git_executable())
        .register_repository(request, streams.standard_output);
    return 0;
  } catch (std::exception const& error) {
    streams.error_output << "Repository registration failed: " << error.what() << '\n';
    return 1;
  }
}

int run_worktree_provision_command(std::span<char* const> const arguments,
                                   WorktreeCommandStreams const& streams) {
  if (arguments.size() != 6) {
    streams.error_output << "usage: workspace_parent --provision-worktree "
                            "<registry-path> <repository-root> <branch> <worktree-path>\n";
    return 2;
  }

  try {
    static_cast<void>(WorktreeProvisioner(configured_git_executable())
                          .provision(
                              WorktreeProvisionRequest{
                                  .repository_root = arguments[3],
                                  .branch = arguments[4],
                                  .worktree_path = arguments[5],
                                  .registry_path = arguments[2],
                              },
                              streams.standard_output));
    return 0;
  } catch (std::exception const& error) {
    streams.error_output << "Worktree operation failed: " << error.what() << '\n';
    return 1;
  }
}

}  // namespace moe::parent
