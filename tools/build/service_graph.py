import yaml
import hashlib
import json
from pathlib import Path

from tools.build.switches import target_switch

# Device profiles on which init starts vm_manager (core/services/core/init/init_manifest.c).
VM_MANAGER_PROFILES = ("desktop", "mobile", "automotive_infotainment")

DESKTOP_SERVICES = ("display_broker", "input_service", "gui_showcase")
MOBILE_SERVICES = ("mobile_telephony", "device_power")
WINDOW_PROGRAMS = ("notes", "uptime", "pictures", "monitor", "terminal")
# Only where a pack or a target asks for them. rt-supervisor or machine_supervisor connects them.
MACHINE_PROGRAMS = ("sensor_hub", "actuator_manager", "machine_controller", "conveyor_simulator",
                    "machine_supervisor", "machine_load")
# Native energy demo: catalog keys, separate from MACHINE_PROGRAMS because the
# logger is not a machine program. rt-supervisor connects them.
ENERGY_PROGRAMS = ("energy_meter_simulator", "energy_logger_app")
ENERGY_EXECUTABLES = ("energy_meter_simulator", "energy_logger")
# Only in the image of the demo
AI_PROGRAMS = ("native_ai_demo",)
AI_EXECUTABLES = ("native_inference_demo",)
# How much GUI a device gets, and the programs that its image has for it. A target can choose
# with the field gui_level.
#   none     servers, sensors, controllers: nothing that draws
#   single   phones, panels, kiosks: the shell has the whole screen
#   windows  desktops: a taskbar, and programs with windows that the user starts
GUI_LEVELS = {
    "none": (),
    "single": DESKTOP_SERVICES,
    "windows": DESKTOP_SERVICES + WINDOW_PROGRAMS,
}
# Without the field, where the target has a boot screen. The build has the programs only for
# these profiles (delivery/cmake/modules/BharatComponentPolicy.cmake).
GUI_LEVEL_OF_PROFILE = {"desktop": "windows", "mobile": "single", "edge": "single",
                        "automotive_infotainment": "single"}


def gui_level(raw_target: dict) -> str:
    """The GUI level of a target. Refuses one that its build could not have."""
    chosen = raw_target.get("gui_level")
    if chosen is not None and chosen not in GUI_LEVELS:
        raise ValueError(f"Unknown gui_level '{chosen}'. There are: {', '.join(GUI_LEVELS)}.")
    profile = raw_target.get("device_profile")
    possible = target_switch(raw_target, "BHARAT_BOOT_GUI") and profile in GUI_LEVEL_OF_PROFILE
    if chosen in (None, "none"):
        return chosen or (GUI_LEVEL_OF_PROFILE[profile] if possible else "none")
    if not possible:
        raise ValueError(f"gui_level '{chosen}' needs BHARAT_BOOT_GUI and one of the device profiles "
                         f"{', '.join(GUI_LEVEL_OF_PROFILE)}.")
    return chosen


LINUX_PROGRAM_ARCHS = ("x86_64", "arm64", "arm32", "riscv64")


def _runs_linux_program(raw_target: dict) -> bool:
    """Whether the kernel has the Linux layer for its programs."""
    return raw_target.get("arch") in LINUX_PROGRAM_ARCHS and target_switch(raw_target, "BHARAT_ENABLE_COMPAT_LINUX")


def resolve_service_graph(target, repo_root: Path, services_of_pack: dict | None = None):
    """The services of a target. A pack takes the place of the services in the target file."""
    catalog_path = repo_root / "interface/contracts/services_catalog.yaml"
    if not catalog_path.exists():
        return {}

    with open(catalog_path, "r") as f:
        catalog = yaml.safe_load(f)

    services = catalog.get("services", {})

    target_services = {}
    device_profile = ""
    level = "none"
    runs_linux_program = False
    if hasattr(target, "source_metadata") and target.source_metadata:
        target_path = Path(target.source_metadata.get("source_path", ""))
        if target_path.exists():
            with open(target_path, "r") as f:
                 raw_target = yaml.safe_load(f)
                 target_services = raw_target.get("services", {})
                 device_profile = raw_target.get("device_profile", "")
                 level = gui_level(raw_target)
                 runs_linux_program = _runs_linux_program(raw_target)
    if services_of_pack is not None:
        target_services = services_of_pack

    runtime_model = target.userspace.runtime_model.upper()

    included = {}

    for svc_name, svc_info in services.items():
        state = "disabled"

        supported = svc_info.get("supported_runtime_models", [])
        if runtime_model not in supported:
            if target_services and svc_name in target_services and target_services[svc_name].get("state") in ("required", "optional"):
                raise ValueError(f"Service '{svc_name}' explicitly enabled but not supported on runtime '{runtime_model}'")
            continue

        if target_services and svc_name in target_services:
            state = target_services[svc_name].get("state", state)
        elif not target_services:
            if svc_name in ["namesvc", "process_manager", "rt_task", "rt_libc"]:
                state = "required"
            elif svc_name == "vm_manager" and device_profile in VM_MANAGER_PROFILES:
                state = "required"
            elif svc_name in ["vm_manager", "devmgr", "faultmgr", "servicemgr", "boot_displayd", "telemetrymgr", "storagemgr", "accelmgr", "app_payload"]:
                state = "disabled"

        if state != "disabled":
            included[svc_name] = {
                "state": state,
                "info": svc_info
            }

    # init checks shared memory and vm_manager with this program wherever init runs.
    if "namesvc" in included and "vm_test_client" in services:
        included.setdefault("vm_test_client", {"state": included["namesvc"]["state"],
                                               "info": services["vm_test_client"]})

    if runs_linux_program and "linux_hello" in services:
        included["linux_hello"] = {"state": "required", "info": services["linux_hello"]}

    if "process_manager" in included:
        for name in GUI_LEVELS[level]:
            if name in services:
                included.setdefault(name, {"state": "required", "info": services[name]})
        if device_profile == "mobile" and level != "none":
            for name in MOBILE_SERVICES:
                if name in services:
                    included.setdefault(name, {"state": "required", "info": services[name]})

    changed = True
    while changed:
        changed = False
        for svc_name, svc_data in list(included.items()):
            if svc_data["state"] == "required":
                deps = svc_data["info"].get("dependencies", [])
                for dep in deps:
                    if dep not in included:
                         raise ValueError(f"Required service '{svc_name}' has missing dependency '{dep}'.")
                    if included[dep]["state"] == "disabled":
                         raise ValueError(f"Required service '{svc_name}' depends on disabled service '{dep}'.")

                    if included[dep]["state"] != "required":
                         included[dep]["state"] = "required"
                         changed = True

    def check_cycle(node, visited, rec_stack):
        visited.add(node)
        rec_stack.add(node)

        deps = included[node]["info"].get("dependencies", [])
        for neighbor in deps:
             if neighbor in included:
                 if neighbor not in visited:
                     if check_cycle(neighbor, visited, rec_stack):
                         return True
                 elif neighbor in rec_stack:
                     return True
        rec_stack.remove(node)
        return False

    visited = set()
    rec_stack = set()
    for svc_name in included:
        if svc_name not in visited:
            if check_cycle(svc_name, visited, rec_stack):
                raise ValueError(f"Dependency cycle detected involving service '{svc_name}'.")

    module_ids = {}
    for svc_name, svc_data in included.items():
        mod_id = svc_data["info"].get("module_id")
        if mod_id:
            if mod_id in module_ids:
                raise ValueError(f"Duplicate module_id '{mod_id}' found in services '{svc_name}' and '{module_ids[mod_id]}'")
            module_ids[mod_id] = svc_name

    graph_str = json.dumps(included, sort_keys=True)
    graph_hash = hashlib.sha256(graph_str.encode("utf-8")).hexdigest()

    included["_metadata"] = {"hash": graph_hash}

    return included
