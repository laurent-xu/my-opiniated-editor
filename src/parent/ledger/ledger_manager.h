#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/parent/ledger/ledger_store.h"
#include "src/parent/ledger/ledger_types.h"

namespace moe::parent {

[[nodiscard]] std::int64_t current_ledger_timestamp_ms();
[[nodiscard]] std::string suggest_ledger_branch_name(LedgerItem const& item);
[[nodiscard]] std::string build_ledger_dispatch_prompt(LedgerItem const& item);
[[nodiscard]] std::optional<std::string> serialize_ledger_item_json(LedgerItem const& item);
[[nodiscard]] std::optional<std::string> serialize_ledger_snapshot_json(
    std::uint64_t revision, LedgerCounts const& counts, std::vector<LedgerItem> const& items);

class LedgerManager {
 public:
  [[nodiscard]] static LedgerManager load(std::filesystem::path directory);
  [[nodiscard]] static LedgerManager load_or_recover(std::filesystem::path directory);

  [[nodiscard]] bool reload_if_changed();

  [[nodiscard]] LedgerMutationResult add(LedgerAddRequest const& request, std::int64_t now_ms);
  [[nodiscard]] LedgerMutationResult update(LedgerUpdateRequest const& request,
                                            std::int64_t now_ms);
  [[nodiscard]] LedgerMutationResult set_status(LedgerItemId const& id, LedgerItemStatus status,
                                                std::int64_t now_ms);
  [[nodiscard]] LedgerMutationResult set_priority_score(LedgerItemId const& id,
                                                        std::string_view scorer,
                                                        LedgerPriorityScore score,
                                                        std::int64_t now_ms);
  [[nodiscard]] LedgerMutationResult clear_priority_score(LedgerItemId const& id,
                                                          std::string_view scorer,
                                                          std::int64_t now_ms);
  [[nodiscard]] LedgerMutationResult record_dispatch(LedgerDispatchRecord const& dispatch,
                                                     std::int64_t now_ms);
  [[nodiscard]] bool remove(LedgerItemId const& id);

  [[nodiscard]] std::vector<LedgerItem> const& items() const noexcept { return snapshot.items; }
  [[nodiscard]] LedgerItem const* find(LedgerItemId const& id) const;
  [[nodiscard]] std::vector<LedgerItem> filter(
      std::optional<LedgerItemStatus> status = std::nullopt,
      std::optional<std::string_view> repository_root = std::nullopt) const;
  [[nodiscard]] LedgerCounts counts() const;
  [[nodiscard]] std::uint64_t revision() const noexcept { return snapshot.revision; }

  [[nodiscard]] bool side_pane_open() const noexcept { return side_pane_visible; }
  bool toggle_side_pane() noexcept;
  void set_side_pane_open(bool open) noexcept;

  [[nodiscard]] std::optional<std::string> const& notice() const noexcept { return status_notice; }
  void set_notice(std::string text);
  void clear_notice() noexcept;

  [[nodiscard]] LedgerStore const& store() const noexcept { return ledger_store; }

 private:
  LedgerManager(LedgerStore store_value, LedgerStoreSnapshot snapshot_value,
                LedgerStoreSignature signature_value);

  void reload_locked();
  void persist_locked();
  void sort_items();

  LedgerStore ledger_store;
  LedgerStoreSnapshot snapshot;
  LedgerStoreSignature last_signature;
  bool side_pane_visible = false;
  std::optional<std::string> status_notice;
};

}  // namespace moe::parent
