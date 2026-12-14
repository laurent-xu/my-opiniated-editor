#include "src/parent/worktree/overlay/worktree_management_overlay.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <map>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "src/base/ascii_whitespace.h"
#include "src/parent/overlay/overlay_footer.h"
#include "src/parent/overlay/path_picker_overlay.h"
#include "src/parent/tray/tray_action_kind.h"
#include "src/parent/tray/tray_id_kind.h"
#include "src/parent/worktree/overlay/worktree_overlay_process.h"
#include "src/parent/worktree/provision/worktree_provisioner.h"
#include "src/parent/worktree/registration/repository_root_state.h"
#include "src/parent/worktree/registration/worktree_repository_registrar.h"
#include "src/parent/worktree/registry/worktree_registry_store.h"
#include "src/parent/worktree/worktree_candidate_finder.h"

namespace moe::parent {

using base::TerminalSize;
using Mode = WorktreeOverlayMode;
using ModeDirection = WorktreeOverlayModeDirection;
using Stage = WorktreeOverlayStage;

namespace {

constexpr unsigned char ESCAPE = 0x1B;
constexpr unsigned char BACKSPACE = 0x7F;
constexpr std::string_view TERMINAL_FOCUS_IN = "\x1b[I";
constexpr std::string_view TERMINAL_FOCUS_OUT = "\x1b[O";
constexpr int DIALOG_HEIGHT = 7;
constexpr std::array<std::string_view, 4> MODE_LABELS{
    "Worktrees",
    "Add worktree",
    "Add repository",
    "Repositories",
};

std::string position_cursor(int const row, int const column) {
  return "\x1b[" + std::to_string(row) + ";" + std::to_string(column) + "H";
}

struct Utf8Glyph {
  std::size_t byte_offset;
  std::size_t byte_length;
  std::size_t column_width;
};

std::size_t code_point_display_width(char32_t const code_point) {
  if (code_point == 0) {
    return 0;
  }
  if ((code_point >= 0x0300U && code_point <= 0x036FU) ||
      (code_point >= 0x1AB0U && code_point <= 0x1AFFU) ||
      (code_point >= 0x1DC0U && code_point <= 0x1DFFU) ||
      (code_point >= 0x20D0U && code_point <= 0x20FFU) ||
      (code_point >= 0xFE20U && code_point <= 0xFE2FU)) {
    return 0;
  }
  if (code_point >= 0x1100U &&
      (code_point <= 0x115FU || code_point == 0x2329U || code_point == 0x232AU ||
       (code_point >= 0x2E80U && code_point <= 0xA4CFU && code_point != 0x303FU) ||
       (code_point >= 0xAC00U && code_point <= 0xD7A3U) ||
       (code_point >= 0xF900U && code_point <= 0xFAFFU) ||
       (code_point >= 0xFE10U && code_point <= 0xFE19U) ||
       (code_point >= 0xFE30U && code_point <= 0xFE6FU) ||
       (code_point >= 0xFF00U && code_point <= 0xFF60U) ||
       (code_point >= 0xFFE0U && code_point <= 0xFFE6U) ||
       (code_point >= 0x1F300U && code_point <= 0x1FAFFU) ||
       (code_point >= 0x20000U && code_point <= 0x3FFFDU))) {
    return 2;
  }
  return 1;
}

std::vector<Utf8Glyph> decode_utf8_glyphs(std::string_view const text) {
  std::vector<Utf8Glyph> glyphs;
  std::size_t index = 0;
  while (index < text.size()) {
    auto const lead = static_cast<unsigned char>(text[index]);
    if (lead < 0x80U) {
      glyphs.push_back({.byte_offset = index, .byte_length = 1U, .column_width = 1U});
      ++index;
      continue;
    }
    std::size_t length = 1U;
    char32_t code_point = lead;
    if ((lead & 0xE0U) == 0xC0U && index + 1U < text.size() &&
        (static_cast<unsigned char>(text[index + 1U]) & 0xC0U) == 0x80U) {
      length = 2U;
      code_point = ((lead & 0x1FU) << 6U) | (static_cast<unsigned char>(text[index + 1U]) & 0x3FU);
    } else if ((lead & 0xF0U) == 0xE0U && index + 2U < text.size() &&
               (static_cast<unsigned char>(text[index + 1U]) & 0xC0U) == 0x80U &&
               (static_cast<unsigned char>(text[index + 2U]) & 0xC0U) == 0x80U) {
      length = 3U;
      code_point = ((lead & 0x0FU) << 12U) |
                   ((static_cast<unsigned char>(text[index + 1U]) & 0x3FU) << 6U) |
                   (static_cast<unsigned char>(text[index + 2U]) & 0x3FU);
    } else if ((lead & 0xF8U) == 0xF0U && index + 3U < text.size() &&
               (static_cast<unsigned char>(text[index + 1U]) & 0xC0U) == 0x80U &&
               (static_cast<unsigned char>(text[index + 2U]) & 0xC0U) == 0x80U &&
               (static_cast<unsigned char>(text[index + 3U]) & 0xC0U) == 0x80U) {
      length = 4U;
      code_point = ((lead & 0x07U) << 18U) |
                   ((static_cast<unsigned char>(text[index + 1U]) & 0x3FU) << 12U) |
                   ((static_cast<unsigned char>(text[index + 2U]) & 0x3FU) << 6U) |
                   (static_cast<unsigned char>(text[index + 3U]) & 0x3FU);
    }
    glyphs.push_back({.byte_offset = index,
                      .byte_length = length,
                      .column_width = code_point_display_width(code_point)});
    index += length;
  }
  return glyphs;
}

struct SlicedLine {
  std::string text;
  std::size_t columns;
};

SlicedLine utf8_prefix(std::string_view const text, std::size_t const max_columns) {
  std::vector<Utf8Glyph> const glyphs = decode_utf8_glyphs(text);
  std::size_t used_columns = 0;
  std::size_t end_byte = 0;
  for (Utf8Glyph const& glyph : glyphs) {
    if (used_columns + glyph.column_width > max_columns) {
      break;
    }
    used_columns += glyph.column_width;
    end_byte = glyph.byte_offset + glyph.byte_length;
  }
  return {.text = std::string(text.substr(0, end_byte)), .columns = used_columns};
}

std::size_t utf8_display_width(std::string_view const text) {
  std::size_t total = 0;
  for (Utf8Glyph const& glyph : decode_utf8_glyphs(text)) {
    total += glyph.column_width;
  }
  return total;
}

std::string visible_tail(std::string const& value, std::size_t const width) {
  std::vector<Utf8Glyph> const glyphs = decode_utf8_glyphs(value);
  std::size_t used_columns = 0;
  std::size_t start_byte = value.size();
  for (Utf8Glyph const& glyph : std::ranges::reverse_view(glyphs)) {
    if (used_columns + glyph.column_width > width) {
      break;
    }
    used_columns += glyph.column_width;
    start_byte = glyph.byte_offset;
  }
  return value.substr(start_byte);
}

void append_filled_line(std::string& output, int const row, std::string const& text,
                        int const columns) {
  std::size_t const width = static_cast<std::size_t>(std::max(columns, 1));
  SlicedLine const displayed = utf8_prefix(text, width);
  output += position_cursor(row, 1);
  output += "\x1b[48;5;236m\x1b[38;5;252m";
  output += displayed.text;
  output.append(width - displayed.columns, ' ');
  output += "\x1b[0m";
}

}  // namespace

std::unique_ptr<WorktreeManagementOverlay> WorktreeManagementOverlay::start(
    std::filesystem::path parent_executable, std::filesystem::path registry_path,
    std::filesystem::path working_directory, std::string git_executable, std::string fzf_executable,
    TrayId active_tray_id, std::vector<TraySnapshot> const& session_trays,
    TerminalSize const size) {
  return std::unique_ptr<WorktreeManagementOverlay>(new WorktreeManagementOverlay(
      std::move(parent_executable), std::move(registry_path), std::move(working_directory),
      std::move(git_executable), std::move(fzf_executable), std::move(active_tray_id),
      session_trays, size));
}

WorktreeManagementOverlay::WorktreeManagementOverlay(
    std::filesystem::path executable, std::filesystem::path registry,
    std::filesystem::path directory, std::string git, std::string fzf, TrayId active_tray,
    std::vector<TraySnapshot> const& session_trays, TerminalSize const initial_size)
    : parent_executable(std::move(executable)),
      registry_path(std::move(registry)),
      working_directory(std::move(directory)),
      git_executable(std::move(git)),
      fzf_executable(std::move(fzf)),
      active_tray_id(std::move(active_tray)),
      size(initial_size),
      helper_process(std::make_unique<WorktreeOverlayProcess>()) {
  update_session_trays(session_trays);
  load_repositories();
  activate_mode();
}

WorktreeManagementOverlay::~WorktreeManagementOverlay() = default;

void WorktreeManagementOverlay::write_input(std::string_view const bytes) {
  if (has_tray_action_confirmation()) {
    return;
  }
  if (is_running()) {
    helper_process->write(bytes);
    return;
  }
  for (unsigned char const byte : bytes) {
    write_mode_switch_input(byte);
  }
}

bool WorktreeManagementOverlay::read_process_output() {
  if (picker != nullptr) {
    return picker->read_process_output();
  }
  return helper_process->read_process_output();
}

bool WorktreeManagementOverlay::refresh_process_state() {
  if (picker != nullptr) {
    bool const changed = picker->refresh_process_state();
    if (!picker->finished()) {
      return changed;
    }

    std::optional<std::filesystem::path> const selected = picker->selected_path();
    std::optional<std::size_t> const selected_index = picker->selected_index();
    picker = nullptr;
    full_redraw_requested = true;
    if (!selected.has_value()) {
      workflow_state.active_error_message() = "No path selected";
      return true;
    }
    if (workflow_state.mode() == Mode::SWITCH_WORKTREE) {
      if (!selected_index.has_value() || *selected_index >= switch_candidate_tray_ids.size() ||
          *selected_index >= switch_candidate_available.size()) {
        workflow_state.error_message(Mode::SWITCH_WORKTREE) = "Selected tray is unavailable";
        return true;
      }
      if (!switch_candidate_available[*selected_index]) {
        start_switch_worktree_picker();
        set_picker_action_error("Worktree is unavailable; use Remove worktree");
        return true;
      }
      tray_to_open = switch_candidate_tray_ids[*selected_index];
      workflow_state.error_message(Mode::SWITCH_WORKTREE).clear();
    } else if (workflow_state.mode() == Mode::ADD_WORKTREE) {
      if (!selected_index.has_value() || *selected_index >= repositories.size()) {
        workflow_state.error_message(Mode::ADD_WORKTREE) = "Selected repository is unavailable";
        return true;
      }
      selected_repository = repositories[*selected_index];
      workflow_state.error_message(Mode::ADD_WORKTREE).clear();
      workflow_state.set_current_stage(Stage::WORKTREE_BRANCH);
    } else if (workflow_state.mode() == Mode::MANAGE_REPOSITORIES) {
      if (!selected_index.has_value() || *selected_index >= repositories.size()) {
        workflow_state.error_message(Mode::MANAGE_REPOSITORIES) =
            "Selected repository is unavailable";
        return true;
      }
      managed_repository = repositories[*selected_index];
      workflow_state.manage_repository_nickname_field().set_value(
          display_index.repository_nickname(*managed_repository).value_or(""));
      workflow_state.error_message(Mode::MANAGE_REPOSITORIES).clear();
      workflow_state.set_current_stage(Stage::MANAGE_REPOSITORY_NICKNAME);
    }
    return true;
  }
  if (workflow_state.current_stage() != Stage::RUNNING ||
      !helper_process->refresh_process_state()) {
    return false;
  }
  workflow_state.set_current_stage(Stage::RESULT);
  if (helper_process->result_succeeded()) {
    registry_mutated = true;
    load_repositories();
    if (workflow_state.mode() == Mode::ADD_WORKTREE) {
      if (!pending_worktree_path.has_value()) {
        throw std::logic_error("successful worktree provision is missing its path");
      }
      tray_to_open = TrayId::worktree(pending_worktree_path.value());
    }
  }
  return true;
}

void WorktreeManagementOverlay::resize(TerminalSize const next_size) {
  size = next_size;
  helper_process->resize(next_size);
  if (picker != nullptr) {
    picker->resize(dialog_terminal_size());
  }
}

std::optional<base::FileDescriptor> WorktreeManagementOverlay::process_file_descriptor() const {
  if (picker != nullptr) {
    return picker->process_file_descriptor();
  }
  return helper_process->file_descriptor();
}

bool WorktreeManagementOverlay::take_full_redraw_request() noexcept {
  return std::exchange(full_redraw_requested, false);
}

bool WorktreeManagementOverlay::take_registry_mutated() noexcept {
  return std::exchange(registry_mutated, false);
}

int WorktreeManagementOverlay::opaque_region_start_row() const noexcept {
  if (picker != nullptr) {
    return std::clamp(picker->available_region_above().rows, 0, std::max(size.rows - 1, 0));
  }
  int const available_rows = std::max(size.rows - OVERLAY_FOOTER_HEIGHT, 0);
  int const height = std::min(DIALOG_HEIGHT, available_rows);
  return std::max(std::max(1, size.rows - height) - 1, 0);
}

std::optional<TrayId> WorktreeManagementOverlay::take_tray_to_open() {
  return std::exchange(tray_to_open, std::nullopt);
}

std::optional<TrayPreviewRequest> WorktreeManagementOverlay::preview_request() const {
  if (workflow_state.mode() != Mode::SWITCH_WORKTREE || picker == nullptr) {
    return std::nullopt;
  }
  std::optional<std::size_t> const index = picker->highlighted_index();
  TerminalSize const available_region = picker->available_region_above();
  if (!index.has_value() || *index >= switch_candidate_tray_ids.size() ||
      available_region.rows <= 0) {
    return std::nullopt;
  }
  return TrayPreviewRequest{
      .tray_id = switch_candidate_tray_ids[*index],
      .origin = TerminalPosition{.row = 0, .column = 0},
      .size = available_region,
      .display_label = *index < switch_candidate_preview_labels.size()
                           ? switch_candidate_preview_labels[*index]
                           : std::string{},
  };
}

std::optional<TrayId> WorktreeManagementOverlay::highlighted_tray_id() const {
  if (workflow_state.mode() != Mode::SWITCH_WORKTREE || picker == nullptr) {
    return std::nullopt;
  }
  std::optional<std::size_t> const index = picker->highlighted_index();
  if (!index.has_value() || *index >= switch_candidate_tray_ids.size()) {
    return std::nullopt;
  }
  return switch_candidate_tray_ids[*index];
}

bool WorktreeManagementOverlay::begin_tray_action_confirmation(TrayActionKind const kind) {
  std::optional<TrayId> const highlighted = highlighted_tray_id();
  if (!highlighted.has_value()) {
    return false;
  }
  tray_action_confirmation = TrayActionRequest{.kind = kind, .tray_id = *highlighted};
  picker_action_error.clear();
  full_redraw_requested = true;
  return true;
}

bool WorktreeManagementOverlay::has_tray_action_confirmation() const noexcept {
  return tray_action_confirmation.has_value();
}

bool WorktreeManagementOverlay::is_editing() const noexcept {
  return workflow_state.active_text_field() != nullptr;
}

bool WorktreeManagementOverlay::is_running() const noexcept {
  return workflow_state.current_stage() == Stage::RUNNING;
}

std::optional<TrayActionRequest> WorktreeManagementOverlay::resolve_tray_action_confirmation(
    bool const confirmed) {
  if (!tray_action_confirmation.has_value()) {
    return std::nullopt;
  }
  std::optional<TrayActionRequest> request = std::exchange(tray_action_confirmation, std::nullopt);
  full_redraw_requested = true;
  return confirmed ? request : std::nullopt;
}

void WorktreeManagementOverlay::cancel_tray_action_confirmation() {
  tray_action_confirmation.reset();
  full_redraw_requested = true;
}

void WorktreeManagementOverlay::set_picker_action_error(std::string message) {
  tray_action_confirmation.reset();
  picker_action_error = std::move(message);
  full_redraw_requested = true;
}

void WorktreeManagementOverlay::refresh_worktree_picker() {
  if (workflow_state.mode() == Mode::MANAGE_REPOSITORIES &&
      workflow_state.current_stage() == Stage::MANAGE_REPOSITORIES_PICKER) {
    load_repositories();
    picker = nullptr;
    start_repository_picker();
    full_redraw_requested = true;
    return;
  }
  if (workflow_state.mode() != Mode::SWITCH_WORKTREE) {
    return;
  }
  tray_action_confirmation.reset();
  picker_action_error.clear();
  picker = nullptr;
  start_switch_worktree_picker();
  full_redraw_requested = true;
}

void WorktreeManagementOverlay::update_session_trays(
    std::vector<TraySnapshot> const& session_trays) {
  std::vector<TrayId> next_ids;
  next_ids.reserve(session_trays.size());
  for (TraySnapshot const& snapshot : session_trays) {
    next_ids.push_back(snapshot.id);
  }
  if (next_ids == session_tray_ids) {
    return;
  }
  session_tray_ids = std::move(next_ids);
  if (workflow_state.mode() == Mode::SWITCH_WORKTREE && picker != nullptr) {
    picker = nullptr;
    start_switch_worktree_picker();
    full_redraw_requested = true;
  }
}

std::optional<std::filesystem::path> WorktreeManagementOverlay::selected_repository_root() const {
  return selected_repository;
}

void WorktreeManagementOverlay::load_repositories() {
  repositories.clear();
  workflow_state.error_message(Mode::ADD_WORKTREE).clear();
  workflow_state.error_message(Mode::MANAGE_REPOSITORIES).clear();
  try {
    persistence::WorktreeRegistry const registry = WorktreeRegistryStore(registry_path).load();
    display_index = WorktreeDisplayIndex::build(registry);
    for (persistence::Repository const& repository : registry.repositories()) {
      repositories.emplace_back(repository.root_path());
    }
    if (repositories.empty()) {
      workflow_state.error_message(Mode::ADD_WORKTREE) = "No registered repositories";
      workflow_state.error_message(Mode::MANAGE_REPOSITORIES) = "No registered repositories";
    }
  } catch (std::exception const& error) {
    display_index = WorktreeDisplayIndex{};
    workflow_state.error_message(Mode::ADD_WORKTREE) = error.what();
    workflow_state.error_message(Mode::MANAGE_REPOSITORIES) = error.what();
  }
}

std::string WorktreeManagementOverlay::footer_output() const {
  return render_overlay_footer(MODE_LABELS, static_cast<std::size_t>(workflow_state.mode()), size);
}

TerminalSize WorktreeManagementOverlay::dialog_terminal_size() const {
  return {
      .rows = std::max(size.rows - OVERLAY_FOOTER_HEIGHT, 1),
      .cols = std::max(size.cols, 1),
  };
}

bool WorktreeManagementOverlay::cycle_mode(ModeDirection const direction) {
  if (is_running() || has_tray_action_confirmation()) {
    return false;
  }
  if (workflow_state.current_stage() == Stage::RESULT) {
    if (workflow_state.mode() == Mode::ADD_WORKTREE) {
      selected_repository.reset();
      pending_worktree_path.reset();
    } else if (workflow_state.mode() == Mode::ADD_REPOSITORY) {
      repository_root.reset();
      pending_clone_url.reset();
    } else if (workflow_state.mode() == Mode::MANAGE_REPOSITORIES) {
      managed_repository.reset();
    }
    helper_process->clear();
    workflow_state.reset();
  }
  tray_action_confirmation.reset();
  picker_action_error.clear();
  workflow_state.cycle_mode(direction);
  if (workflow_state.current_stage() == Stage::WORKTREE_REPOSITORY ||
      workflow_state.current_stage() == Stage::MANAGE_REPOSITORIES_PICKER) {
    load_repositories();
  }
  activate_mode();
  full_redraw_requested = true;
  return true;
}

void WorktreeManagementOverlay::activate_mode() {
  picker = nullptr;
  mode_switch_sequence.clear();
  input_sequence_state = InputSequenceState::NORMAL;
  input_control_sequence_parameters.clear();
  if (workflow_state.mode() == Mode::SWITCH_WORKTREE) {
    start_switch_worktree_picker();
  } else if ((workflow_state.mode() == Mode::ADD_WORKTREE &&
              workflow_state.current_stage() == Stage::WORKTREE_REPOSITORY) ||
             (workflow_state.mode() == Mode::MANAGE_REPOSITORIES &&
              workflow_state.current_stage() == Stage::MANAGE_REPOSITORIES_PICKER)) {
    start_repository_picker();
  }
}

void WorktreeManagementOverlay::start_switch_worktree_picker() {
  try {
    std::vector<AvailableWorktree> const available =
        WorktreeCandidateFinder(git_executable).find_available_details(registry_path);
    std::set<std::filesystem::path> available_paths;
    std::map<std::filesystem::path, std::string> branch_map;
    for (AvailableWorktree const& entry : available) {
      available_paths.insert(entry.path);
      if (entry.branch.has_value() && !entry.branch->empty()) {
        branch_map.emplace(entry.path, *entry.branch);
      }
    }
    persistence::WorktreeRegistry const registry = WorktreeRegistryStore(registry_path).load();
    display_index = WorktreeDisplayIndex::build(registry, std::move(branch_map));

    struct SwitchCandidate {
      std::filesystem::path label;
      std::string preview_label;
      TrayId tray_id;
      bool available;
      std::size_t access_rank;
    };

    auto const access_rank_for = [this](TrayId const& tray_id) -> std::size_t {
      auto const position = std::ranges::find(session_tray_ids, tray_id);
      if (position == session_tray_ids.end()) {
        return session_tray_ids.size();
      }
      return static_cast<std::size_t>(std::distance(session_tray_ids.begin(), position));
    };

    std::vector<SwitchCandidate> switch_candidates;
    for (persistence::Repository const& repository : registry.repositories()) {
      for (persistence::Worktree const& worktree : repository.worktrees()) {
        std::filesystem::path const path(worktree.path());
        bool const is_available = available_paths.contains(path);
        TrayId tray_id = TrayId::worktree(path);
        std::size_t const rank = access_rank_for(tray_id);
        std::string const display_label = display_index.format_worktree_label(path);
        switch_candidates.push_back(SwitchCandidate{
            .label = is_available ? display_label : display_label + " [unavailable]",
            .preview_label = display_label,
            .tray_id = std::move(tray_id),
            .available = is_available,
            .access_rank = rank,
        });
      }
    }
    for (std::size_t index = 0; index < session_tray_ids.size(); ++index) {
      TrayId const& tray_id = session_tray_ids[index];
      if (tray_id.kind() != TrayIdKind::ANONYMOUS) {
        continue;
      }
      std::string const number = std::to_string(tray_id.anonymous_number().value());
      std::string label("Esc+");
      label.append(number).append("  /anonymous/").append(number);
      switch_candidates.push_back(SwitchCandidate{
          .label = std::move(label),
          .preview_label = "/anonymous/" + number,
          .tray_id = tray_id,
          .available = true,
          .access_rank = index,
      });
    }
    std::ranges::stable_sort(switch_candidates, {}, &SwitchCandidate::access_rank);

    std::vector<std::filesystem::path> candidates;
    candidates.reserve(switch_candidates.size());
    switch_candidate_tray_ids.clear();
    switch_candidate_tray_ids.reserve(switch_candidates.size());
    switch_candidate_preview_labels.clear();
    switch_candidate_preview_labels.reserve(switch_candidates.size());
    switch_candidate_available.clear();
    switch_candidate_available.reserve(switch_candidates.size());
    for (SwitchCandidate& candidate : switch_candidates) {
      candidates.push_back(std::move(candidate.label));
      switch_candidate_tray_ids.push_back(std::move(candidate.tray_id));
      switch_candidate_preview_labels.push_back(std::move(candidate.preview_label));
      switch_candidate_available.push_back(candidate.available);
    }
    if (candidates.empty()) {
      workflow_state.error_message(Mode::SWITCH_WORKTREE) = "No available tracked worktrees";
      return;
    }
    std::size_t initial_index = 0;
    if (auto const active_candidate = std::ranges::find(switch_candidate_tray_ids, active_tray_id);
        active_candidate != switch_candidate_tray_ids.end()) {
      initial_index = static_cast<std::size_t>(
          std::distance(switch_candidate_tray_ids.begin(), active_candidate));
    }
    workflow_state.error_message(Mode::SWITCH_WORKTREE).clear();
    picker = PathPickerOverlay::start(fzf_executable, candidates, "Worktree> ",
                                      dialog_terminal_size(), initial_index);
  } catch (std::exception const& error) {
    workflow_state.error_message(Mode::SWITCH_WORKTREE) = error.what();
  }
}

void WorktreeManagementOverlay::start_repository_picker() {
  if (repositories.empty()) {
    workflow_state.active_error_message() = "No registered repositories";
    return;
  }
  try {
    workflow_state.active_error_message().clear();
    std::vector<std::filesystem::path> display_candidates;
    display_candidates.reserve(repositories.size());
    for (std::filesystem::path const& repository : repositories) {
      display_candidates.emplace_back(display_index.format_repository_picker_line(repository));
    }
    picker = PathPickerOverlay::start(fzf_executable, display_candidates, "Repository> ",
                                      dialog_terminal_size());
  } catch (std::exception const& error) {
    workflow_state.active_error_message() = error.what();
  }
}

void WorktreeManagementOverlay::write_mode_input(std::string_view const bytes) {
  if (picker != nullptr) {
    picker->write_input(bytes);
    return;
  }
  if (workflow_state.current_stage() == Stage::RESULT) {
    return;
  }
  if (workflow_state.current_stage() == Stage::SWITCH_WORKTREE) {
    if (bytes.find('\r') != std::string_view::npos || bytes.find('\n') != std::string_view::npos) {
      start_switch_worktree_picker();
    }
    return;
  }
  for (unsigned char const byte : bytes) {
    write_editing_input(byte);
  }
}

void WorktreeManagementOverlay::write_mode_switch_input(unsigned char const byte) {
  if (mode_switch_sequence.empty()) {
    if (byte == '\t') {
      static_cast<void>(cycle_mode(ModeDirection::NEXT));
      return;
    }
    if (byte == ESCAPE) {
      mode_switch_sequence.push_back(static_cast<char>(byte));
      return;
    }
    char const value = static_cast<char>(byte);
    write_mode_input(std::string_view(&value, 1));
    return;
  }

  mode_switch_sequence.push_back(static_cast<char>(byte));
  if (mode_switch_sequence.size() == 2U && (byte == '[' || byte == 'O')) {
    return;
  }
  if (mode_switch_sequence == "\x1b[Z") {
    mode_switch_sequence.clear();
    static_cast<void>(cycle_mode(ModeDirection::PREVIOUS));
    return;
  }
  if (mode_switch_sequence.size() == 2U ||
      (mode_switch_sequence.size() == 3U && mode_switch_sequence[1] == 'O') ||
      (byte >= 0x40U && byte <= 0x7EU)) {
    std::string sequence = std::exchange(mode_switch_sequence, {});
    if (sequence == TERMINAL_FOCUS_IN || sequence == TERMINAL_FOCUS_OUT) {
      return;
    }
    write_mode_input(sequence);
  }
}

std::string WorktreeManagementOverlay::redraw_output() const {
  std::string output = footer_output();
  output += picker != nullptr ? picker->redraw_output() : dialog_redraw_output();
  output += picker_action_output();
  return output;
}

std::string WorktreeManagementOverlay::picker_action_output() const {
  if (!tray_action_confirmation.has_value() && picker_action_error.empty()) {
    return {};
  }

  std::string message;
  std::string background = "\x1b[48;5;52m";
  if (tray_action_confirmation.has_value()) {
    TrayId const& tray_id = tray_action_confirmation->tray_id;
    std::string const target =
        tray_id.kind() == TrayIdKind::ANONYMOUS
            ? "/anonymous/" + std::to_string(tray_id.anonymous_number().value())
            : display_index.format_worktree_label(tray_id.worktree_root());
    std::string_view const prefix =
        tray_action_confirmation->kind == TrayActionKind::CLEAR ? "Clear " : "Remove ";
    constexpr std::string_view SUFFIX = "? [y/N]";
    std::size_t const width = static_cast<std::size_t>(std::max(size.cols, 1));
    if (prefix.size() + target.size() + SUFFIX.size() <= width) {
      message = std::string(prefix) + target + std::string(SUFFIX);
    } else if (width > prefix.size() + SUFFIX.size() + 3U) {
      std::size_t const target_width = width - prefix.size() - SUFFIX.size() - 3U;
      message = std::string(prefix) + "..." + target.substr(target.size() - target_width) +
                std::string(SUFFIX);
    } else {
      message = tray_action_confirmation->kind == TrayActionKind::CLEAR ? "Clear? [y/N]"
                                                                        : "Remove? [y/N]";
    }
  } else {
    message = picker_action_error;
    background = "\x1b[48;5;88m";
  }

  int const columns = std::max(size.cols, 1);
  auto const width = static_cast<std::size_t>(columns);
  if (utf8_display_width(message) > width) {
    message = visible_tail(message, width);
  }
  std::size_t const used_columns = utf8_display_width(message);
  if (used_columns < width) {
    message.append(width - used_columns, ' ');
  }
  int const row = std::max(size.rows - OVERLAY_FOOTER_HEIGHT, 1);
  return position_cursor(row, 1) + background + "\x1b[38;5;255m" + message + "\x1b[0m";
}

std::string WorktreeManagementOverlay::dialog_redraw_output() const {
  int const available_rows = std::max(size.rows - OVERLAY_FOOTER_HEIGHT, 0);
  int const height = std::min(DIALOG_HEIGHT, available_rows);
  if (height == 0) {
    return {};
  }
  int const first_row = std::max(1, size.rows - height);
  int const columns = std::max(size.cols, 1);
  auto const width = static_cast<std::size_t>(columns);
  std::optional<std::filesystem::path> const selected_repository = selected_repository_root();
  std::vector<std::string> lines(static_cast<std::size_t>(height));
  std::size_t input_cursor_column = 1;
  auto const displayed_input = [&](TerminalTextField const& field) {
    std::string const prompt = "> " + field.value();
    std::size_t const cursor_byte = 2U + std::min(field.cursor_offset(), field.value().size());
    std::vector<Utf8Glyph> const glyphs = decode_utf8_glyphs(prompt);
    std::size_t cursor_column = 0;
    for (Utf8Glyph const& glyph : glyphs) {
      if (glyph.byte_offset >= cursor_byte) {
        break;
      }
      cursor_column += glyph.column_width;
    }
    std::size_t const target_start_column =
        cursor_column >= width ? cursor_column - width + 1U : 0U;
    std::size_t start_index = 0;
    std::size_t start_column = 0;
    while (start_index < glyphs.size() && start_column < target_start_column) {
      start_column += glyphs[start_index].column_width;
      ++start_index;
    }
    std::size_t const start_byte =
        start_index < glyphs.size() ? glyphs[start_index].byte_offset : prompt.size();
    std::size_t visible_columns = 0;
    std::size_t end_byte = start_byte;
    for (std::size_t index = start_index; index < glyphs.size(); ++index) {
      if (visible_columns + glyphs[index].column_width > width) {
        break;
      }
      visible_columns += glyphs[index].column_width;
      end_byte = glyphs[index].byte_offset + glyphs[index].byte_length;
    }
    input_cursor_column = cursor_column >= start_column ? (cursor_column - start_column + 1U) : 1U;
    return prompt.substr(start_byte, end_byte - start_byte);
  };

  Stage const stage = workflow_state.current_stage();
  if (stage == Stage::SWITCH_WORKTREE) {
    if (height > 2) {
      lines[2] = workflow_state.error_message(Mode::SWITCH_WORKTREE);
    }
    if (height > 5) {
      lines[5] = "Enter: reopen selector | Tab: next mode";
    }
  } else if (stage == Stage::WORKTREE_REPOSITORY || stage == Stage::MANAGE_REPOSITORIES_PICKER) {
    if (height > 1) {
      lines[1] = workflow_state.active_error_message();
    }
    if (height > 6) {
      lines[6] = "Enter: reopen selector | Tab: next mode";
    }
  } else if (stage == Stage::WORKTREE_BRANCH) {
    if (height > 1 && selected_repository.has_value()) {
      lines[1] =
          visible_tail(display_index.format_repository_picker_line(*selected_repository), width);
    }
    if (height > 2) {
      lines[2] = workflow_state.error_message(Mode::ADD_WORKTREE);
    }
    if (height > 4) {
      lines[4] = "Branch:";
    }
    if (height > 5 && workflow_state.active_text_field() != nullptr) {
      lines[5] = displayed_input(*workflow_state.active_text_field());
    }
    if (height > 6) {
      lines[6] = "Enter: continue | Tab / Shift+Tab: change section";
    }
  } else if (stage == Stage::REPOSITORY_ROOT || stage == Stage::REPOSITORY_CLONE_URL ||
             stage == Stage::REPOSITORY_NICKNAME) {
    if (height > 1 && stage != Stage::REPOSITORY_ROOT && repository_root.has_value()) {
      lines[1] = visible_tail(repository_root->string(), width);
    }
    if (height > 2) {
      lines[2] = workflow_state.error_message(Mode::ADD_REPOSITORY);
    }
    if (height > 4) {
      if (stage == Stage::REPOSITORY_ROOT) {
        lines[4] = "Repository root:";
      } else if (stage == Stage::REPOSITORY_CLONE_URL) {
        lines[4] = "Clone URL:";
      } else {
        lines[4] = "Nickname (optional):";
      }
    }
    if (height > 5 && workflow_state.active_text_field() != nullptr) {
      lines[5] = displayed_input(*workflow_state.active_text_field());
    }
    if (height > 6) {
      lines[6] = stage == Stage::REPOSITORY_NICKNAME
                     ? "Enter: register | Tab / Shift+Tab: change section"
                     : "Enter: continue | Tab / Shift+Tab: change section";
    }
  } else if (stage == Stage::MANAGE_REPOSITORY_NICKNAME) {
    if (height > 1 && managed_repository.has_value()) {
      lines[1] = visible_tail(managed_repository->string(), width);
    }
    if (height > 2) {
      lines[2] = workflow_state.error_message(Mode::MANAGE_REPOSITORIES);
    }
    if (height > 4) {
      lines[4] = "Nickname (empty to clear):";
    }
    if (height > 5 && workflow_state.active_text_field() != nullptr) {
      lines[5] = displayed_input(*workflow_state.active_text_field());
    }
    if (height > 6) {
      lines[6] = "Enter: save | Tab / Shift+Tab: change section";
    }
  } else {
    std::vector<std::string> const& transcript_lines = helper_process->transcript_lines();
    std::string const& transcript_line = helper_process->transcript_line();
    std::size_t const transcript_capacity = height > 2 ? static_cast<std::size_t>(height - 2) : 0U;
    std::size_t const transcript_start = transcript_lines.size() > transcript_capacity
                                             ? transcript_lines.size() - transcript_capacity
                                             : 0U;
    std::size_t output_row = 1;
    for (std::size_t index = transcript_start;
         index < transcript_lines.size() && output_row + 1U < static_cast<std::size_t>(height);
         ++index, ++output_row) {
      lines[output_row] = transcript_lines[index];
    }
    if (!transcript_line.empty() && output_row + 1U < static_cast<std::size_t>(height)) {
      lines[output_row] = transcript_line;
    }
    if (height > 1) {
      std::string result_line = "Working";
      if (stage == Stage::RESULT) {
        result_line = helper_process->result_succeeded() ? "Completed" : "Failed";
      }
      lines[static_cast<std::size_t>(height - 1)] = std::move(result_line);
    }
  }

  std::string output("\x1b[?25l");
  for (int offset = 0; offset < height; ++offset) {
    append_filled_line(output, first_row + offset, lines[static_cast<std::size_t>(offset)],
                       columns);
  }

  if (workflow_state.active_text_field() != nullptr && stage != Stage::RUNNING &&
      stage != Stage::RESULT && height > 5) {
    output += position_cursor(first_row + 5, static_cast<int>(input_cursor_column));
    output += "\x1b[?25h";
  }
  return output;
}

void WorktreeManagementOverlay::write_editing_input(unsigned char const byte) {
  if (input_sequence_state == InputSequenceState::ESCAPE) {
    input_sequence_state = byte == '[' || byte == 'O' ? InputSequenceState::CONTROL_SEQUENCE
                                                      : InputSequenceState::NORMAL;
    input_control_sequence_parameters.clear();
    return;
  }
  if (input_sequence_state == InputSequenceState::CONTROL_SEQUENCE) {
    if (byte >= 0x40U && byte <= 0x7EU) {
      handle_input_control_sequence(byte);
      input_sequence_state = InputSequenceState::NORMAL;
      input_control_sequence_parameters.clear();
    } else if (byte >= 0x20U && byte <= 0x3FU && input_control_sequence_parameters.size() < 16U) {
      input_control_sequence_parameters.push_back(static_cast<char>(byte));
    } else {
      input_sequence_state = InputSequenceState::NORMAL;
      input_control_sequence_parameters.clear();
    }
    return;
  }
  if (byte == ESCAPE) {
    input_sequence_state = InputSequenceState::ESCAPE;
    return;
  }
  if (byte == '\r' || byte == '\n') {
    submit_input();
    return;
  }

  TerminalTextField* const field = workflow_state.active_text_field();
  if (field == nullptr) {
    return;
  }
  if (byte == BACKSPACE || byte == '\b') {
    field->backspace();
    workflow_state.active_error_message().clear();
    return;
  }
  if (byte >= 0x20U) {
    field->insert(byte);
    workflow_state.active_error_message().clear();
  }
}

void WorktreeManagementOverlay::handle_input_control_sequence(unsigned char const final_byte) {
  if (final_byte == 'D') {
    if (TerminalTextField* const field = workflow_state.active_text_field(); field != nullptr) {
      field->move_cursor_left();
    }
  } else if (final_byte == 'C') {
    if (TerminalTextField* const field = workflow_state.active_text_field(); field != nullptr) {
      field->move_cursor_right();
    }
  } else if (final_byte == 'H' ||
             (final_byte == '~' && (input_control_sequence_parameters == "1" ||
                                    input_control_sequence_parameters == "7"))) {
    if (TerminalTextField* const field = workflow_state.active_text_field(); field != nullptr) {
      field->move_cursor_to_start();
    }
  } else if (final_byte == 'F' ||
             (final_byte == '~' && (input_control_sequence_parameters == "4" ||
                                    input_control_sequence_parameters == "8"))) {
    if (TerminalTextField* const field = workflow_state.active_text_field(); field != nullptr) {
      field->move_cursor_to_end();
    }
  } else if (final_byte == '~' && input_control_sequence_parameters == "3") {
    if (TerminalTextField* const field = workflow_state.active_text_field(); field != nullptr) {
      field->delete_at_cursor();
    }
  }
}

void WorktreeManagementOverlay::submit_input() {
  switch (workflow_state.current_stage()) {
    case Stage::WORKTREE_REPOSITORY:
      submit_worktree_repository();
      break;
    case Stage::WORKTREE_BRANCH:
      submit_worktree_branch();
      break;
    case Stage::REPOSITORY_ROOT:
      submit_repository_root();
      break;
    case Stage::REPOSITORY_CLONE_URL:
      submit_clone_url();
      break;
    case Stage::REPOSITORY_NICKNAME:
      submit_repository_nickname();
      break;
    case Stage::MANAGE_REPOSITORIES_PICKER:
      submit_manage_repositories_picker();
      break;
    case Stage::MANAGE_REPOSITORY_NICKNAME:
      submit_manage_repository_nickname();
      break;
    default:
      break;
  }
}

void WorktreeManagementOverlay::submit_worktree_repository() {
  if (!selected_repository_root().has_value()) {
    start_repository_picker();
    return;
  }
  workflow_state.error_message(Mode::ADD_WORKTREE).clear();
  workflow_state.set_current_stage(Stage::WORKTREE_BRANCH);
}

void WorktreeManagementOverlay::submit_worktree_branch() {
  std::string const branch = base::trim_ascii_whitespace(workflow_state.branch_field().value());
  try {
    std::optional<std::filesystem::path> const selected_repository = selected_repository_root();
    if (!selected_repository.has_value()) {
      throw std::logic_error("selected repository is missing");
    }
    pending_worktree_path = derived_worktree_path(*selected_repository, branch);
    workflow_state.branch_field().set_value(branch);
    workflow_state.error_message(Mode::ADD_WORKTREE).clear();
    start_worktree_provision();
  } catch (std::exception const& error) {
    workflow_state.error_message(Mode::ADD_WORKTREE) = error.what();
  }
}

void WorktreeManagementOverlay::submit_repository_root() {
  try {
    std::filesystem::path const next_root =
        resolved_path(workflow_state.repository_root_field(), "repository root");
    RepositoryRootState const state = inspect_repository_root(next_root);
    bool const root_changed = !repository_root.has_value() || *repository_root != next_root;
    repository_root = next_root;
    pending_clone_url.reset();
    if (root_changed) {
      workflow_state.repository_nickname_field().set_value(
          display_index.repository_nickname(*repository_root).value_or(""));
    }
    workflow_state.error_message(Mode::ADD_REPOSITORY).clear();
    if (state == RepositoryRootState::EMPTY) {
      workflow_state.set_current_stage(Stage::REPOSITORY_CLONE_URL);
      return;
    }
    workflow_state.set_current_stage(Stage::REPOSITORY_NICKNAME);
  } catch (std::exception const& error) {
    workflow_state.error_message(Mode::ADD_REPOSITORY) = error.what();
  }
}

void WorktreeManagementOverlay::submit_clone_url() {
  std::string const clone_url =
      base::trim_ascii_whitespace(workflow_state.clone_url_field().value());
  if (clone_url.empty()) {
    workflow_state.error_message(Mode::ADD_REPOSITORY) = "Clone URL must not be empty";
    return;
  }
  pending_clone_url = clone_url;
  workflow_state.error_message(Mode::ADD_REPOSITORY).clear();
  workflow_state.set_current_stage(Stage::REPOSITORY_NICKNAME);
}

void WorktreeManagementOverlay::submit_repository_nickname() {
  if (!repository_root.has_value()) {
    workflow_state.error_message(Mode::ADD_REPOSITORY) = "Repository root is missing";
    return;
  }
  try {
    std::string const nickname = WorktreeRegistryStore::normalize_nickname(
        workflow_state.repository_nickname_field().value());
    if (!nickname.empty()) {
      if (std::optional<std::filesystem::path> const owner =
              display_index.find_repository_by_nickname(nickname);
          owner.has_value() && *owner != *repository_root) {
        throw std::invalid_argument("duplicate repository nickname: " + nickname);
      }
    }
    workflow_state.repository_nickname_field().set_value(nickname);
    workflow_state.error_message(Mode::ADD_REPOSITORY).clear();
    std::optional<std::string> nickname_argument;
    if (!nickname.empty() || display_index.repository_nickname(*repository_root).has_value()) {
      nickname_argument = nickname;
    }
    start_registration(pending_clone_url, std::move(nickname_argument));
  } catch (std::exception const& error) {
    workflow_state.error_message(Mode::ADD_REPOSITORY) = error.what();
  }
}

void WorktreeManagementOverlay::submit_manage_repositories_picker() {
  load_repositories();
  start_repository_picker();
}

void WorktreeManagementOverlay::submit_manage_repository_nickname() {
  if (!managed_repository.has_value()) {
    workflow_state.error_message(Mode::MANAGE_REPOSITORIES) = "Selected repository is missing";
    return;
  }
  try {
    WorktreeRegistryStore(registry_path)
        .set_repository_nickname(*managed_repository,
                                 workflow_state.manage_repository_nickname_field().value());
    registry_mutated = true;
    managed_repository.reset();
    workflow_state.reset();
    load_repositories();
    start_repository_picker();
    full_redraw_requested = true;
  } catch (std::exception const& error) {
    workflow_state.error_message(Mode::MANAGE_REPOSITORIES) = error.what();
  }
}

void WorktreeManagementOverlay::start_registration(std::optional<std::string> clone_url,
                                                   std::optional<std::string> nickname) {
  if (!repository_root.has_value()) {
    throw std::logic_error("repository root is missing");
  }
  std::vector<std::string> command{
      parent_executable.string(),
      "--register-worktree-repository",
      registry_path.string(),
      repository_root->string(),
  };
  if (clone_url.has_value()) {
    command.push_back(*clone_url);
  }
  if (nickname.has_value()) {
    command.emplace_back("--nickname");
    command.push_back(*nickname);
  }

  helper_process->start(command, working_directory, size);
  workflow_state.set_current_stage(Stage::RUNNING);
}

void WorktreeManagementOverlay::start_worktree_provision() {
  std::optional<std::filesystem::path> const selected_repository = selected_repository_root();
  if (!selected_repository.has_value() || !pending_worktree_path.has_value()) {
    throw std::logic_error("worktree provision inputs are missing");
  }
  std::vector<std::string> const command{
      parent_executable.string(),
      "--provision-worktree",
      registry_path.string(),
      selected_repository->string(),
      workflow_state.branch_field().value(),
      pending_worktree_path->string(),
  };

  helper_process->start(command, working_directory, size);
  workflow_state.set_current_stage(Stage::RUNNING);
}

std::filesystem::path WorktreeManagementOverlay::resolved_path(
    TerminalTextField const& field, std::string const& description) const {
  std::string value = base::trim_ascii_whitespace(field.value());
  if (value.empty()) {
    throw std::invalid_argument(description + " must not be empty");
  }
  if (value == "~" || value.starts_with("~/")) {
    char const* home = std::getenv("HOME");
    if (home == nullptr || home[0] == '\0') {
      throw std::runtime_error("HOME is required to expand ~");
    }
    value =
        value == "~" ? std::string(home) : (std::filesystem::path(home) / value.substr(2)).string();
  }

  std::filesystem::path path(value);
  if (path.is_relative()) {
    path = working_directory / path;
  }
  std::error_code error;
  std::filesystem::path const normalized = std::filesystem::weakly_canonical(path, error);
  if (error != std::error_code{}) {
    throw std::invalid_argument("Failed to resolve " + description + ": " + path.string());
  }
  return normalized;
}

}  // namespace moe::parent
