import sys
from unittest.mock import Mock, patch

from tools.nirmaan.commands.package import run


def test_package_full_gui_shortcuts_call_target_packager():
    targets = (
        ("desktop-x86_64-full-gui", "x86_64"),
        ("desktop-arm64-full-gui", "arm64"),
        ("desktop-riscv64-full-gui", "riscv64"),
    )
    for shortcut, architecture in targets:
        completed = Mock(returncode=0)
        with patch(
            "tools.nirmaan.commands.package.subprocess.run", return_value=completed
        ) as execute:
            assert run(["--target", shortcut]) == 0

        execute.assert_called_once_with(
            [
                sys.executable,
                "tools/build.py",
                "package",
                "--target-yaml",
                f"delivery/targets/qemu/{architecture}_desktop_full_gui.yaml",
            ]
        )


def test_package_propagates_packager_failure():
    with patch("tools.nirmaan.commands.package.subprocess.run", return_value=Mock(returncode=7)):
        assert run(["--target", "delivery/targets/qemu/x86_64_desktop_full_gui.yaml"]) == 7
