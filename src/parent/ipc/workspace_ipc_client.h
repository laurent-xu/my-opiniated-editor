#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "src/parent/ipc/workspace_ipc_channel.h"

namespace moe::parent {

int run_clipboard_copy_command();
int run_clipboard_paste_command();
int run_editor_bridge_command();
[[nodiscard]] std::optional<std::string> register_cli_agent_launch(std::string_view provider);

[[nodiscard]] std::optional<IpcJsonResult> send_ledger_list_ipc(
    LedgerListIpcRequest const& request);
[[nodiscard]] std::optional<IpcJsonResult> send_ledger_add_ipc(LedgerAddIpcRequest const& request);
[[nodiscard]] std::optional<IpcJsonResult> send_ledger_update_ipc(
    LedgerUpdateIpcRequest const& request);
[[nodiscard]] std::optional<IpcJsonResult> send_ledger_delete_ipc(std::string_view item_id);
[[nodiscard]] std::optional<IpcJsonResult> send_list_workspace_ipc();
[[nodiscard]] std::optional<IpcJsonResult> send_spawn_agent_ipc(
    SpawnAgentIpcRequest const& request);
[[nodiscard]] std::optional<IpcJsonResult> send_set_repository_nickname_ipc(
    RepositoryNicknameIpcRequest const& request);
[[nodiscard]] std::optional<IpcJsonResult> send_review_reply_ipc(
    ReviewReplyIpcRequest const& request);

}  // namespace moe::parent
