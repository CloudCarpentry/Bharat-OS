from pathlib import Path

from tools.nirmaan.commands.verify import run

REPO_ROOT = Path(__file__).resolve().parents[3]


def test_valid_target_passes():
    assert run(["--target", str(REPO_ROOT / "delivery/targets/qemu/x86_64_desktop_headless.yaml")]) == 0


def test_missing_target_fails():
    assert run(["--target", "no_such_target.yaml"]) == 1


def test_malformed_target_fails(tmp_path):
    bad = tmp_path / "bad.yaml"
    bad.write_text("name: bad\n")
    assert run(["--target", str(bad)]) == 1
