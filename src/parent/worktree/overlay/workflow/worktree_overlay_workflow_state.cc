#include "src/parent/worktree/overlay/workflow/worktree_overlay_workflow_state.h"

#include <stdexcept>
#include <string>

namespace moe::parent {
namespace {

WorktreeOverlayMode cycled_mode(WorktreeOverlayMode const mode,
                                WorktreeOverlayModeDirection const direction) noexcept {
  switch (direction) {
    case WorktreeOverlayModeDirection::NEXT:
      switch (mode) {
        case WorktreeOverlayMode::SWITCH_WORKTREE:
          return WorktreeOverlayMode::ADD_WORKTREE;
        case WorktreeOverlayMode::ADD_WORKTREE:
          return WorktreeOverlayMode::ADD_REPOSITORY;
        case WorktreeOverlayMode::ADD_REPOSITORY:
          return WorktreeOverlayMode::MANAGE_REPOSITORIES;
        case WorktreeOverlayMode::MANAGE_REPOSITORIES:
          return WorktreeOverlayMode::SWITCH_WORKTREE;
      }
      break;
    case WorktreeOverlayModeDirection::PREVIOUS:
      switch (mode) {
        case WorktreeOverlayMode::SWITCH_WORKTREE:
          return WorktreeOverlayMode::MANAGE_REPOSITORIES;
        case WorktreeOverlayMode::ADD_WORKTREE:
          return WorktreeOverlayMode::SWITCH_WORKTREE;
        case WorktreeOverlayMode::ADD_REPOSITORY:
          return WorktreeOverlayMode::ADD_WORKTREE;
        case WorktreeOverlayMode::MANAGE_REPOSITORIES:
          return WorktreeOverlayMode::ADD_REPOSITORY;
      }
      break;
  }
  return mode;
}

}  // namespace

WorktreeOverlayMode WorktreeOverlayWorkflowState::mode() const noexcept { return active_mode; }

WorktreeOverlayStage WorktreeOverlayWorkflowState::current_stage() const noexcept {
  switch (active_mode) {
    case WorktreeOverlayMode::SWITCH_WORKTREE:
      return WorktreeOverlayStage::SWITCH_WORKTREE;
    case WorktreeOverlayMode::ADD_WORKTREE:
      return worktree_stage;
    case WorktreeOverlayMode::ADD_REPOSITORY:
      return repository_stage;
    case WorktreeOverlayMode::MANAGE_REPOSITORIES:
      return manage_repositories_stage;
  }
  return WorktreeOverlayStage::SWITCH_WORKTREE;
}

void WorktreeOverlayWorkflowState::set_current_stage(WorktreeOverlayStage const stage) {
  if (active_mode == WorktreeOverlayMode::ADD_WORKTREE) {
    worktree_stage = stage;
    return;
  }
  if (active_mode == WorktreeOverlayMode::ADD_REPOSITORY) {
    repository_stage = stage;
    return;
  }
  if (active_mode == WorktreeOverlayMode::MANAGE_REPOSITORIES) {
    manage_repositories_stage = stage;
    return;
  }
  throw std::logic_error("switch-worktree mode does not have a mutable stage");
}

void WorktreeOverlayWorkflowState::reset() noexcept {
  switch (active_mode) {
    case WorktreeOverlayMode::SWITCH_WORKTREE:
      switch_worktree_error.clear();
      break;
    case WorktreeOverlayMode::ADD_WORKTREE:
      worktree_stage = WorktreeOverlayStage::WORKTREE_REPOSITORY;
      branch.clear();
      worktree_error.clear();
      break;
    case WorktreeOverlayMode::ADD_REPOSITORY:
      repository_stage = WorktreeOverlayStage::REPOSITORY_ROOT;
      repository_root.clear();
      clone_url.clear();
      repository_nickname.clear();
      repository_error.clear();
      break;
    case WorktreeOverlayMode::MANAGE_REPOSITORIES:
      manage_repositories_stage = WorktreeOverlayStage::MANAGE_REPOSITORIES_PICKER;
      manage_repository_nickname.clear();
      manage_repositories_error.clear();
      break;
  }
}

void WorktreeOverlayWorkflowState::cycle_mode(
    WorktreeOverlayModeDirection const direction) noexcept {
  active_mode = cycled_mode(active_mode, direction);
}

TerminalTextField* WorktreeOverlayWorkflowState::active_text_field() noexcept {
  switch (current_stage()) {
    case WorktreeOverlayStage::WORKTREE_BRANCH:
      return &branch;
    case WorktreeOverlayStage::REPOSITORY_ROOT:
      return &repository_root;
    case WorktreeOverlayStage::REPOSITORY_CLONE_URL:
      return &clone_url;
    case WorktreeOverlayStage::REPOSITORY_NICKNAME:
      return &repository_nickname;
    case WorktreeOverlayStage::MANAGE_REPOSITORY_NICKNAME:
      return &manage_repository_nickname;
    default:
      return nullptr;
  }
}

TerminalTextField const* WorktreeOverlayWorkflowState::active_text_field() const noexcept {
  switch (current_stage()) {
    case WorktreeOverlayStage::WORKTREE_BRANCH:
      return &branch;
    case WorktreeOverlayStage::REPOSITORY_ROOT:
      return &repository_root;
    case WorktreeOverlayStage::REPOSITORY_CLONE_URL:
      return &clone_url;
    case WorktreeOverlayStage::REPOSITORY_NICKNAME:
      return &repository_nickname;
    case WorktreeOverlayStage::MANAGE_REPOSITORY_NICKNAME:
      return &manage_repository_nickname;
    default:
      return nullptr;
  }
}

TerminalTextField& WorktreeOverlayWorkflowState::branch_field() noexcept { return branch; }

TerminalTextField const& WorktreeOverlayWorkflowState::branch_field() const noexcept {
  return branch;
}

TerminalTextField& WorktreeOverlayWorkflowState::repository_root_field() noexcept {
  return repository_root;
}

TerminalTextField const& WorktreeOverlayWorkflowState::repository_root_field() const noexcept {
  return repository_root;
}

TerminalTextField& WorktreeOverlayWorkflowState::clone_url_field() noexcept { return clone_url; }

TerminalTextField const& WorktreeOverlayWorkflowState::clone_url_field() const noexcept {
  return clone_url;
}

TerminalTextField& WorktreeOverlayWorkflowState::repository_nickname_field() noexcept {
  return repository_nickname;
}

TerminalTextField const& WorktreeOverlayWorkflowState::repository_nickname_field() const noexcept {
  return repository_nickname;
}

TerminalTextField& WorktreeOverlayWorkflowState::manage_repository_nickname_field() noexcept {
  return manage_repository_nickname;
}

TerminalTextField const& WorktreeOverlayWorkflowState::manage_repository_nickname_field()
    const noexcept {
  return manage_repository_nickname;
}

std::string& WorktreeOverlayWorkflowState::active_error_message() noexcept {
  return error_message(active_mode);
}

std::string const& WorktreeOverlayWorkflowState::active_error_message() const noexcept {
  return error_message(active_mode);
}

std::string& WorktreeOverlayWorkflowState::error_message(WorktreeOverlayMode const mode) noexcept {
  switch (mode) {
    case WorktreeOverlayMode::SWITCH_WORKTREE:
      return switch_worktree_error;
    case WorktreeOverlayMode::ADD_WORKTREE:
      return worktree_error;
    case WorktreeOverlayMode::ADD_REPOSITORY:
      return repository_error;
    case WorktreeOverlayMode::MANAGE_REPOSITORIES:
      return manage_repositories_error;
  }
  return switch_worktree_error;
}

std::string const& WorktreeOverlayWorkflowState::error_message(
    WorktreeOverlayMode const mode) const noexcept {
  switch (mode) {
    case WorktreeOverlayMode::SWITCH_WORKTREE:
      return switch_worktree_error;
    case WorktreeOverlayMode::ADD_WORKTREE:
      return worktree_error;
    case WorktreeOverlayMode::ADD_REPOSITORY:
      return repository_error;
    case WorktreeOverlayMode::MANAGE_REPOSITORIES:
      return manage_repositories_error;
  }
  return switch_worktree_error;
}

}  // namespace moe::parent
