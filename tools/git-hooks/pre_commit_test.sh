#!/usr/bin/env bash
set -euo pipefail

readonly RUNFILES_ROOT="$TEST_SRCDIR/$TEST_WORKSPACE"
readonly COMMIT_WRAPPER="$RUNFILES_ROOT/tools/git/commit"
readonly COMMIT_MODE="$RUNFILES_ROOT/tools/git/commit_mode.sh"
readonly COMMIT_FILES="$RUNFILES_ROOT/tools/git-hooks/commit_files.sh"
readonly INSTALL_HOOK="$RUNFILES_ROOT/tools/git-hooks/install.sh"
readonly PRE_COMMIT="$RUNFILES_ROOT/tools/git-hooks/pre-commit"

temp_root="$(mktemp -d)"
trap 'rm -rf "$temp_root"' EXIT

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

assert_log_contains() {
  local log_file="$1"
  local expected="$2"

  grep -Fxq "$expected" "$log_file" ||
    fail "expected '$expected' in $log_file"
}

assert_log_excludes() {
  local log_file="$1"
  local unexpected="$2"

  if grep -Fxq "$unexpected" "$log_file"; then
    fail "did not expect '$unexpected' in $log_file"
  fi
}

initialize_repository() {
  local repository="$1"

  git init -q "$repository"
  git -C "$repository" config user.email "hook-test@example.com"
  git -C "$repository" config user.name "Hook Test"
  mkdir -p \
    "$repository/.git/hooks" \
    "$repository/fake-bin" \
    "$repository/src" \
    "$repository/tools/bazel" \
    "$repository/tools/git" \
    "$repository/tools/git-hooks"

  cp "$COMMIT_MODE" "$repository/tools/git/commit_mode.sh"
  cp "$COMMIT_FILES" "$repository/tools/git-hooks/commit_files.sh"
  cp "$PRE_COMMIT" "$repository/.git/hooks/pre-commit"
  chmod +x "$repository/.git/hooks/pre-commit"

  cat >"$repository/fake-bin/clang-format" <<'EOF'
#!/usr/bin/env bash
printf 'format:%s\n' "${@: -1}" >>"$HOOK_TEST_LOG"
EOF
  cat >"$repository/fake-bin/clang-tidy" <<'EOF'
#!/usr/bin/env bash
printf 'tidy:%s\n' "$1" >>"$HOOK_TEST_LOG"
EOF
  cat >"$repository/fake-bin/bazel" <<'EOF'
#!/usr/bin/env bash
printf 'bazel:%s\n' "$*" >>"$HOOK_TEST_LOG"
EOF
  cat >"$repository/tools/bazel/refresh_compile_commands.sh" <<'EOF'
#!/usr/bin/env bash
printf 'refresh\n' >>"$HOOK_TEST_LOG"
EOF
  chmod +x \
    "$repository/fake-bin/clang-format" \
    "$repository/fake-bin/clang-tidy" \
    "$repository/fake-bin/bazel" \
    "$repository/tools/bazel/refresh_compile_commands.sh"
}

commit_without_hook() {
  local repository="$1"
  local message="$2"

  git -C "$repository" add -A
  git -C "$repository" commit -q --no-verify -m "$message"
}

run_repository_commit() {
  local repository="$1"
  local log_file="$2"
  shift 2

  (
    cd "$repository"
    HOOK_TEST_LOG="$log_file" \
      PATH="$repository/fake-bin:$PATH" \
      "$COMMIT_WRAPPER" "$@"
  )
}

test_normal_commit_selects_only_index_diff() {
  local repository="$temp_root/normal"
  local log_file="$repository/hook.log"

  initialize_repository "$repository"
  printf 'int previous;\n' >"$repository/src/previous.cc"
  commit_without_hook "$repository" "previous"

  printf 'int selected;\n' >"$repository/src/selected.cc"
  git -C "$repository" add src/selected.cc
  run_repository_commit "$repository" "$log_file" -q -m "normal"

  assert_log_contains "$log_file" "refresh"
  assert_log_contains "$log_file" "format:src/selected.cc"
  assert_log_contains "$log_file" "tidy:src/selected.cc"
  assert_log_excludes "$log_file" "format:src/previous.cc"
  assert_log_excludes "$log_file" "tidy:src/previous.cc"
}

test_amend_selects_complete_proposed_commit() {
  local repository="$temp_root/amend"
  local log_file="$repository/hook.log"

  initialize_repository "$repository"
  printf 'int base;\n' >"$repository/src/base.cc"
  commit_without_hook "$repository" "base"

  printf 'int unchanged_from_head;\n' >"$repository/src/unchanged_from_head.cc"
  commit_without_hook "$repository" "to amend"
  printf 'int newly_staged;\n' >"$repository/src/newly_staged.cc"
  git -C "$repository" add src/newly_staged.cc

  run_repository_commit "$repository" "$log_file" -q --amend --no-edit

  assert_log_contains "$log_file" "format:src/unchanged_from_head.cc"
  assert_log_contains "$log_file" "tidy:src/unchanged_from_head.cc"
  assert_log_contains "$log_file" "format:src/newly_staged.cc"
  assert_log_contains "$log_file" "tidy:src/newly_staged.cc"
  assert_log_excludes "$log_file" "format:src/base.cc"
  assert_log_excludes "$log_file" "tidy:src/base.cc"
}

test_root_amend_uses_empty_base_tree() {
  local repository="$temp_root/root-amend"
  local log_file="$repository/hook.log"

  initialize_repository "$repository"
  printf 'int root_commit;\n' >"$repository/src/root_commit.cc"
  commit_without_hook "$repository" "root"

  run_repository_commit "$repository" "$log_file" -q --amend --no-edit

  assert_log_contains "$log_file" "format:src/root_commit.cc"
  assert_log_contains "$log_file" "tidy:src/root_commit.cc"
}

test_python_only_commit_skips_cpp_setup() {
  local repository="$temp_root/python-only"
  local log_file="$repository/hook.log"

  initialize_repository "$repository"
  printf '# baseline\n' >"$repository/README.md"
  commit_without_hook "$repository" "base"

  mkdir -p "$repository/test"
  printf 'value = 1\n' >"$repository/test/selected.py"
  git -C "$repository" add test/selected.py
  run_repository_commit "$repository" "$log_file" -q -m "python only"

  assert_log_contains \
    "$log_file" \
    "bazel:--batch run //tools/python:pyformat -- --check ."
  assert_log_excludes "$log_file" "refresh"
  if grep -Eq '^(format|tidy):' "$log_file"; then
    fail "Python-only commit unexpectedly ran a C++ tool"
  fi
}

test_clang_tidy_output_does_not_invoke_cat_from_path() {
  local repository="$temp_root/no-cat-tidy"
  local log_file="$repository/hook.log"
  local output_file="$repository/commit.out"

  initialize_repository "$repository"
  printf 'int base;\n' >"$repository/src/base.cc"
  commit_without_hook "$repository" "base"

  cat >"$repository/fake-bin/cat" <<'EOF'
#!/usr/bin/env bash
printf 'cat-invoked\n' >>"$HOOK_TEST_LOG"
exit 99
EOF
  cat >"$repository/fake-bin/clang-tidy" <<'EOF'
#!/usr/bin/env bash
printf 'tidy:%s\n' "$1" >>"$HOOK_TEST_LOG"
printf 'src/broken.cc:1:5: error: unchecked access [bugprone-unchecked-optional-access]\n'
printf '    1 |   auto const x = "\\n";\n'
printf '      |   ^~~~\n'
printf '2 warnings generated.\n'
exit 1
EOF
  chmod +x \
    "$repository/fake-bin/cat" \
    "$repository/fake-bin/clang-tidy"

  printf 'int broken;\n' >"$repository/src/broken.cc"
  git -C "$repository" add src/broken.cc
  if run_repository_commit "$repository" "$log_file" -q -m "broken" >"$output_file" 2>&1; then
    fail "expected commit to fail when clang-tidy reports an error"
  fi

  assert_log_contains "$log_file" "tidy:src/broken.cc"
  assert_log_excludes "$log_file" "cat-invoked"
  assert_log_contains \
    "$output_file" \
    "src/broken.cc:1:5: error: unchecked access [bugprone-unchecked-optional-access]"
  assert_log_contains "$output_file" '    1 |   auto const x = "\n";'
  assert_log_contains "$output_file" "      |   ^~~~"
  assert_log_excludes "$output_file" "2 warnings generated."
}

test_missing_tool_message_does_not_invoke_cat_from_path() {
  local repository="$temp_root/no-cat-missing-tool"
  local log_file="$repository/hook.log"
  local output_file="$repository/commit.out"
  local minimal_bin="$repository/minimal-bin"
  local git_bin
  local bash_bin
  local env_bin
  local dirname_bin

  initialize_repository "$repository"
  printf 'int base;\n' >"$repository/src/base.cc"
  commit_without_hook "$repository" "base"

  git_bin="$(command -v git)"
  bash_bin="$(command -v bash)"
  env_bin="$(command -v env)"
  dirname_bin="$(command -v dirname)"
  mkdir -p "$minimal_bin"
  ln -s "$git_bin" "$minimal_bin/git"
  ln -s "$bash_bin" "$minimal_bin/bash"
  ln -s "$env_bin" "$minimal_bin/env"
  ln -s "$dirname_bin" "$minimal_bin/dirname"
  cat >"$minimal_bin/cat" <<'EOF'
#!/usr/bin/env bash
printf 'cat-invoked\n' >>"$HOOK_TEST_LOG"
exit 99
EOF
  cp "$repository/fake-bin/clang-tidy" "$minimal_bin/clang-tidy"
  chmod +x "$minimal_bin/cat" "$minimal_bin/clang-tidy"

  printf 'int missing_format;\n' >"$repository/src/missing_format.cc"
  git -C "$repository" add src/missing_format.cc
  if (
    cd "$repository"
    HOOK_TEST_LOG="$log_file" \
      PATH="$minimal_bin" \
      "$COMMIT_WRAPPER" -q -m "missing clang-format"
  ) >"$output_file" 2>&1; then
    fail "expected commit to fail when clang-format is missing"
  fi

  if [[ -f "$log_file" ]]; then
    assert_log_excludes "$log_file" "cat-invoked"
  fi
  assert_log_contains \
    "$output_file" \
    "clang-format is required for this repo's pre-commit hook."
}

test_install_script_delegates_to_tracked_pre_commit_and_preserves_other_hooks() {
  local repository="$temp_root/install-delegates"
  local log_file="$repository/hook.log"

  initialize_repository "$repository"
  mkdir -p "$repository/tools/git-hooks"
  cp "$PRE_COMMIT" "$repository/tools/git-hooks/pre-commit"
  chmod +x "$repository/tools/git-hooks/pre-commit"
  printf '#!/usr/bin/env bash\nprintf "commit-msg\\n" >>"$HOOK_TEST_LOG"\n' \
    >"$repository/.git/hooks/commit-msg"
  chmod +x "$repository/.git/hooks/commit-msg"

  (
    cd "$repository"
    "$INSTALL_HOOK"
  )

  # Replace tracked pre-commit with a marker script after installation to verify
  # the installed shim delegates dynamically rather than running a stale copy.
  printf '#!/usr/bin/env bash\nprintf "delegated-pre-commit\\n" >>"$HOOK_TEST_LOG"\n' \
    >"$repository/tools/git-hooks/pre-commit"
  chmod +x "$repository/tools/git-hooks/pre-commit"

  printf 'int delegated;\n' >"$repository/src/delegated.cc"
  git -C "$repository" add src/delegated.cc
  run_repository_commit "$repository" "$log_file" -q -m "delegated"

  assert_log_contains "$log_file" "delegated-pre-commit"
  assert_log_contains "$log_file" "commit-msg"
}

test_existing_cpp_edit_skips_compile_commands_refresh() {
  local repository="$temp_root/skip-refresh"
  local log_file="$repository/hook.log"

  initialize_repository "$repository"
  printf 'int existing;\n' >"$repository/src/existing.cc"
  printf 'extern int existing;\n' >"$repository/src/existing.h"
  commit_without_hook "$repository" "base"

  printf '[{"file": "src/existing.cc", "arguments": []}]\n' \
    >"$repository/compile_commands.json"
  printf 'int existing = 1;\n' >"$repository/src/existing.cc"
  printf 'extern int existing; // updated\n' >"$repository/src/existing.h"
  git -C "$repository" add src/existing.cc src/existing.h
  run_repository_commit "$repository" "$log_file" -q -m "edit existing"

  assert_log_excludes "$log_file" "refresh"
  assert_log_contains "$log_file" "format:src/existing.cc"
  assert_log_contains "$log_file" "format:src/existing.h"
  assert_log_contains "$log_file" "tidy:src/existing.cc"
  assert_log_contains "$log_file" "tidy:src/existing.h"
}

test_build_file_change_triggers_compile_commands_refresh() {
  local repository="$temp_root/build-refresh"
  local log_file="$repository/hook.log"

  initialize_repository "$repository"
  printf 'int existing;\n' >"$repository/src/existing.cc"
  printf '# build\n' >"$repository/src/BUILD.bazel"
  commit_without_hook "$repository" "base"

  printf '[{"file": "src/existing.cc", "arguments": []}]\n' \
    >"$repository/compile_commands.json"
  printf 'int existing = 2;\n' >"$repository/src/existing.cc"
  printf '# build updated\n' >"$repository/src/BUILD.bazel"
  git -C "$repository" add src/existing.cc src/BUILD.bazel
  run_repository_commit "$repository" "$log_file" -q -m "edit build and cpp"

  assert_log_contains "$log_file" "refresh"
  assert_log_contains "$log_file" "tidy:src/existing.cc"
}

test_new_cpp_file_missing_from_compile_commands_triggers_refresh() {
  local repository="$temp_root/new-cpp-refresh"
  local log_file="$repository/hook.log"

  initialize_repository "$repository"
  printf 'int existing;\n' >"$repository/src/existing.cc"
  commit_without_hook "$repository" "base"

  printf '[{"file": "src/existing.cc", "arguments": []}]\n' \
    >"$repository/compile_commands.json"
  printf 'int added = 1;\n' >"$repository/src/added.cc"
  git -C "$repository" add src/added.cc
  run_repository_commit "$repository" "$log_file" -q -m "add cpp file"

  assert_log_contains "$log_file" "refresh"
  assert_log_contains "$log_file" "tidy:src/added.cc"
}

test_normal_commit_selects_only_index_diff
test_amend_selects_complete_proposed_commit
test_root_amend_uses_empty_base_tree
test_python_only_commit_skips_cpp_setup
test_clang_tidy_output_does_not_invoke_cat_from_path
test_missing_tool_message_does_not_invoke_cat_from_path
test_install_script_delegates_to_tracked_pre_commit_and_preserves_other_hooks
test_existing_cpp_edit_skips_compile_commands_refresh
test_build_file_change_triggers_compile_commands_refresh
test_new_cpp_file_missing_from_compile_commands_triggers_refresh
