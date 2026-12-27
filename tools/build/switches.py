"""What the value of a build switch means. Anything but these values is an error, not OFF."""

ON = ("ON", "TRUE", "1", "YES", "Y")
OFF = ("OFF", "FALSE", "0", "NO", "N")


def is_on(value, name: str) -> bool:
    """value: from a YAML file (true, "ON", ...) or from CMakeCache.txt."""
    text = str(value).strip().upper()
    if text in ON:
        return True
    if text in OFF:
        return False
    raise ValueError(f"{name}: '{value}' is neither ON nor OFF")


def target_switch(raw_target: dict, name: str) -> bool:
    """A switch of a target file. A switch that the file does not name is off."""
    return is_on(raw_target.get("build", {}).get("cmake_defs", {}).get(name, "OFF"), name)
