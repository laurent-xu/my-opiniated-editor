"""Tests verifying checked-in cross-provider agent skill parity and metadata."""

from __future__ import annotations

import os
import pathlib
import re
import subprocess
import tempfile
import unittest

CANONICAL_PROVIDER_DIR = ".agents/skills"
MIRRORED_PROVIDER_DIRS = (
    ".codex/skills",
    ".claude/skills",
)
EXPECTED_SKILLS = frozenset(
    {
        "manual-test",
        "moe-ledger-and-trays",
        "run-bazel-tests",
    }
)
PROVIDER_NEUTRAL_SKILLS = frozenset(
    {
        "manual-test",
        "run-bazel-tests",
    }
)


def runfiles_root() -> pathlib.Path:
    return pathlib.Path(os.environ["TEST_SRCDIR"], os.environ["TEST_WORKSPACE"])


def runfile_path(relative: str) -> pathlib.Path:
    return runfiles_root() / relative


def runfile_source_path(path: pathlib.Path) -> pathlib.Path:
    """Return the underlying workspace path for a Bazel runfile symlink."""
    if not path.is_symlink():
        return path
    target = pathlib.Path(os.readlink(path))
    if not target.is_absolute():
        return path.parent / target
    return target


def parse_frontmatter(text: str) -> dict[str, str]:
    lines = text.splitlines()
    if len(lines) < 3 or lines[0].strip() != "---":
        raise AssertionError("SKILL.md must begin with a YAML frontmatter '---' fence")
    fields: dict[str, str] = {}
    closing_index = None
    for index, line in enumerate(lines[1:], start=1):
        if line.strip() == "---":
            closing_index = index
            break
        if ":" not in line:
            raise AssertionError(f"Malformed frontmatter line: {line!r}")
        key, value = line.split(":", 1)
        fields[key.strip()] = value.strip()
    if closing_index is None:
        raise AssertionError("SKILL.md frontmatter is missing a closing '---' fence")
    return fields


def parse_openai_yaml(text: str) -> dict[str, str]:
    lines = [line for line in text.splitlines() if line.strip()]
    if not lines or lines[0].strip() != "interface:":
        raise AssertionError("openai.yaml must start with an 'interface:' mapping")
    fields: dict[str, str] = {}
    for line in lines[1:]:
        if not line.startswith("  ") or ":" not in line:
            raise AssertionError(f"Unexpected openai.yaml line: {line!r}")
        key, raw_value = line.strip().split(":", 1)
        value = raw_value.strip()
        if len(value) >= 2 and value[0] == value[-1] and value[0] in ('"', "'"):
            value = value[1:-1]
        fields[key.strip()] = value
    return fields


def skill_dir_names(provider_rel: str) -> set[str]:
    provider_dir = runfile_path(provider_rel)
    return {entry.name for entry in provider_dir.iterdir() if entry.is_dir()}


class SkillPathsTest(unittest.TestCase):
    def test_cross_provider_skill_directory_parity(self) -> None:
        canonical_names = skill_dir_names(CANONICAL_PROVIDER_DIR)
        self.assertTrue(
            EXPECTED_SKILLS.issubset(canonical_names),
            f"Missing expected skills under {CANONICAL_PROVIDER_DIR}: "
            f"{sorted(EXPECTED_SKILLS - canonical_names)}",
        )

        for provider_rel in MIRRORED_PROVIDER_DIRS:
            self.assertEqual(
                canonical_names,
                skill_dir_names(provider_rel),
                f"Skill set under {provider_rel} drifted from {CANONICAL_PROVIDER_DIR}",
            )

        for skill_name in sorted(canonical_names):
            self.assertTrue(
                runfile_path(
                    f"{CANONICAL_PROVIDER_DIR}/{skill_name}/SKILL.md"
                ).is_file()
            )
            self.assertFalse(
                runfile_path(
                    f"{CANONICAL_PROVIDER_DIR}/{skill_name}/agents/openai.yaml"
                ).exists(),
                f"Codex-only openai.yaml must not live under {CANONICAL_PROVIDER_DIR}",
            )
            self.assertFalse(
                runfile_path(
                    f".claude/skills/{skill_name}/agents/openai.yaml"
                ).exists(),
                "Codex-only openai.yaml must not live under .claude/skills",
            )
            self.assertTrue(
                runfile_path(
                    f".codex/skills/{skill_name}/agents/openai.yaml"
                ).is_file(),
                f"Missing Codex metadata for {skill_name}",
            )

    def test_provider_skill_files_match_canonical_and_are_regular_files(self) -> None:
        for skill_name in sorted(skill_dir_names(CANONICAL_PROVIDER_DIR)):
            canonical = runfile_path(f"{CANONICAL_PROVIDER_DIR}/{skill_name}/SKILL.md")
            canonical_bytes = canonical.read_bytes()
            self.assertFalse(
                runfile_source_path(canonical).is_symlink(),
                f"Canonical {CANONICAL_PROVIDER_DIR}/{skill_name}/SKILL.md must be a regular file",
            )

            for provider_rel in MIRRORED_PROVIDER_DIRS:
                provider_skill = runfile_path(f"{provider_rel}/{skill_name}/SKILL.md")
                self.assertTrue(
                    provider_skill.is_file(),
                    f"Missing SKILL.md at {provider_rel}/{skill_name}/SKILL.md",
                )
                self.assertEqual(
                    canonical_bytes,
                    provider_skill.read_bytes(),
                    f"Content drift between {canonical} and {provider_skill}",
                )
                # Codex CLI ignores per-file SKILL.md symlinks; keep provider mirrors
                # as regular files enforced byte-identical by this test.
                self.assertFalse(
                    runfile_source_path(provider_skill).is_symlink(),
                    f"{provider_rel}/{skill_name}/SKILL.md must be a regular mirrored "
                    "file rather than a file symlink",
                )

    def test_canonical_skills_have_ascii_frontmatter_and_expected_wording(self) -> None:
        for skill_name in sorted(skill_dir_names(CANONICAL_PROVIDER_DIR)):
            skill_path = runfile_path(f"{CANONICAL_PROVIDER_DIR}/{skill_name}/SKILL.md")
            text = skill_path.read_bytes().decode("ascii")
            frontmatter = parse_frontmatter(text)
            self.assertEqual(skill_name, frontmatter.get("name"))
            self.assertTrue(
                frontmatter.get("description"),
                f"{skill_name} SKILL.md must define a non-empty description",
            )
            if skill_name in PROVIDER_NEUTRAL_SKILLS:
                self.assertNotIn(
                    "Use when Codex",
                    text,
                    f"{skill_name} SKILL.md should remain provider-neutral",
                )

        manual_test_text = (
            runfile_path(f"{CANONICAL_PROVIDER_DIR}/manual-test/SKILL.md")
            .read_bytes()
            .decode("ascii")
        )
        self.assertNotIn("https://<server-ip>:7683/", manual_test_text)
        self.assertIn(":10000/", manual_test_text)
        self.assertIn("127.0.0.1:7683", manual_test_text)

    def test_codex_openai_yaml_metadata(self) -> None:
        for skill_name in sorted(skill_dir_names(".codex/skills")):
            yaml_path = runfile_path(f".codex/skills/{skill_name}/agents/openai.yaml")
            text = yaml_path.read_bytes().decode("ascii")
            metadata = parse_openai_yaml(text)
            self.assertTrue(metadata.get("display_name"))
            self.assertTrue(metadata.get("short_description"))
            default_prompt = metadata.get("default_prompt", "")
            self.assertIn(
                f"${skill_name}",
                default_prompt,
                f"openai.yaml for {skill_name} must reference ${skill_name}",
            )

    def test_agents_md_skill_references_exist_for_all_providers(self) -> None:
        agents_md = runfile_path("AGENTS.md").read_bytes().decode("ascii")
        referenced_skills = set(
            re.findall(r"(?<![A-Za-z0-9_])\$([a-z][a-z0-9-]*)\b", agents_md)
        )
        self.assertTrue(
            {"run-bazel-tests", "manual-test"}.issubset(referenced_skills),
            f"AGENTS.md must reference $run-bazel-tests and $manual-test; found {sorted(referenced_skills)}",
        )

        for provider_rel in (CANONICAL_PROVIDER_DIR, *MIRRORED_PROVIDER_DIRS):
            available = skill_dir_names(provider_rel)
            missing = referenced_skills - available
            self.assertEqual(
                set(),
                missing,
                f"AGENTS.md references skills missing from {provider_rel}: {sorted(missing)}",
            )

    def test_install_script_links_only_ledger_skill_and_resolves_symlinks(self) -> None:
        install_script = runfile_path("tools/skills/install.sh")
        canonical_ledger = runfile_path(
            f"{CANONICAL_PROVIDER_DIR}/moe-ledger-and-trays/SKILL.md"
        )
        canonical_bytes = canonical_ledger.read_bytes()

        with tempfile.TemporaryDirectory() as tmp_dir:
            tmp_path = pathlib.Path(tmp_dir)
            codex_home = tmp_path / "codex_home"
            gemini_config = tmp_path / "gemini_config"
            env = {
                "PATH": os.environ.get("PATH", ""),
                "HOME": str(tmp_path),
                "CODEX_HOME": str(codex_home),
                "GEMINI_CONFIG_DIR": str(gemini_config),
            }
            result = subprocess.run(
                [str(install_script), "--worktree", str(runfiles_root())],
                env=env,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(
                0,
                result.returncode,
                f"install.sh failed:\nstdout: {result.stdout}\nstderr: {result.stderr}",
            )

            codex_entries = sorted(
                entry.name for entry in (codex_home / "skills").iterdir()
            )
            gemini_entries = sorted(
                entry.name for entry in (gemini_config / "skills").iterdir()
            )
            self.assertEqual(["moe-ledger-and-trays"], codex_entries)
            self.assertEqual(["moe-ledger-and-trays"], gemini_entries)

            codex_link = codex_home / "skills" / "moe-ledger-and-trays"
            gemini_link = gemini_config / "skills" / "moe-ledger-and-trays"
            self.assertTrue(codex_link.is_symlink())
            self.assertTrue(gemini_link.is_symlink())

            codex_skill_md = codex_link / "SKILL.md"
            gemini_skill_md = gemini_link / "SKILL.md"
            self.assertEqual(canonical_bytes, codex_skill_md.read_bytes())
            self.assertEqual(canonical_bytes, gemini_skill_md.read_bytes())
            self.assertTrue((codex_link / "agents" / "openai.yaml").is_file())


if __name__ == "__main__":
    unittest.main()
