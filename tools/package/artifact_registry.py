from pathlib import Path

from tools.package.transforms.elf_to_bin import apply_elf_to_bin
from tools.package.transforms.multiboot_elf_fix import apply_multiboot_elf_fix


class ArtifactRegistry:
    def __init__(self):
        self.transforms = {
            "elf_to_bin": apply_elf_to_bin,
            "multiboot_elf_fix": apply_multiboot_elf_fix,
        }

    def get_transform(self, transform_name):
        if transform_name not in self.transforms:
            raise ValueError(f"Unknown transform: {transform_name}")
        return self.transforms[transform_name]

    @staticmethod
    def _is_unsafe_path(path, allow_absolute: bool = False) -> bool:
        if path is None:
            return True
        try:
            text = str(path).strip()
        except Exception:
            return True
        if not text:
            return True
        posix = text.replace("\\", "/")
        if ".." in posix.split("/"):
            return True
        if not allow_absolute:
            if posix.startswith("/") or posix.startswith("//"):
                return True
            if len(posix) >= 2 and posix[1] == ":" and posix[0].isalpha():
                return True
        return False

    def validate_transforms(self, transforms, build_dir) -> None:
        """Fail-closed validation before invoking transforms."""
        build_dir = Path(build_dir)
        outputs_seen = set()
        norm_inputs = []
        norm_outputs = []
        for idx, cfg in enumerate(transforms):
            t_type = getattr(cfg, "type", None)
            t_input = getattr(cfg, "input", None)
            t_output = getattr(cfg, "output", None)
            if t_type not in self.transforms:
                raise ValueError(f"Unknown transform: {t_type}")
            if self._is_unsafe_path(t_input) or self._is_unsafe_path(t_output):
                raise ValueError(f"Unsafe transform path at index {idx}: {t_input!r} -> {t_output!r}")
            if t_input == t_output:
                raise ValueError(f"Conflicting transform input/output at index {idx}: {t_input!r}")
            in_norm = str(t_input).replace("\\", "/")
            out_norm = str(t_output).replace("\\", "/")
            norm_inputs.append(in_norm)
            norm_outputs.append(out_norm)
            if out_norm in outputs_seen:
                raise ValueError(f"Duplicate transform output destination: {out_norm}")
            outputs_seen.add(out_norm)

        # ordering / circular dependencies
        for i in range(len(transforms)):
            for j in range(len(transforms)):
                if i == j:
                    continue
                if norm_outputs[i] is not None and norm_outputs[i] == norm_inputs[j] and i > j:
                    raise ValueError(
                        f"Incorrect transform ordering: transform[{j}] consumes output of transform[{i}]"
                    )
        for i in range(len(transforms)):
            for j in range(i + 1, len(transforms)):
                if (norm_outputs[i] == norm_inputs[j] and norm_outputs[j] == norm_inputs[i]):
                    raise ValueError(
                        f"Circular transform dependency between transform[{i}] and transform[{j}]"
                    )

    def apply_transform(self, transform_name, input_path, output_path):
        transform_func = self.get_transform(transform_name)
        if self._is_unsafe_path(input_path, allow_absolute=True) or self._is_unsafe_path(output_path, allow_absolute=True):
            raise ValueError(f"Unsafe transform path: {input_path!r} -> {output_path!r}")
        if str(input_path) == str(output_path):
            raise ValueError(f"Conflicting transform input/output path: {input_path!r}")
        return transform_func(input_path, output_path)
