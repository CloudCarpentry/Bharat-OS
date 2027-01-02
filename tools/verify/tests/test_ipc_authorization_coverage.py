"""Focused tests for tools/verify/ipc_authorization_coverage.py.

All fixtures are synthetic temporary repositories. They validate analyzer
behavior only and are not evidence that any real Bharat-OS service is secure.
"""

from __future__ import annotations

import copy
import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from verify import ipc_authorization_coverage as cov


DEFAULT_AUTH_HELPER = r"""
int demo_authorize(const bh_ipc_envelope_t *env) {
    int auth_status = bharat_cap_validate(env->authority_cap,
                                          BHARAT_CAP_OBJ_SERVICE,
                                          env->sender_process_object_id,
                                          BHARAT_CAP_RIGHT_READ);
    if (auth_status != 0) {
        return -1;
    }
    return 0;
}
"""


class RepoFixture:
    def __init__(self, root: Path) -> None:
        self.root = root
        self.write("interface/contracts/services_catalog.yaml", "services: {}\n")
        self.write("interface/contracts/implementation_maturity.json", '{"implementations": []}\n')

    def write(self, rel: str, text: str) -> Path:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")
        return path

    def write_json_contract(self, service: str, ops: dict[str, int], extra: str = "") -> None:
        enum_lines = ",\n".join(f"    {name} = {value}" for name, value in ops.items())
        self.write(
            f"interface/include/bharat/uapi/{service}/contract.h",
            f"#ifndef SYNTHETIC_{service.upper()}_CONTRACT_H\n"
            f"#define SYNTHETIC_{service.upper()}_CONTRACT_H\n"
            f"typedef enum {service}_opcode {{\n{enum_lines}\n}} {service}_opcode_t;\n"
            f"{extra}\n#endif\n",
        )

    def add_service(
        self,
        service: str,
        ops: dict[str, int],
        cases: str,
        handlers: str = "",
        *,
        dispatcher_extra: str = "",
        helpers: str = DEFAULT_AUTH_HELPER,
        main_extra: str = "",
        header_extra: str = "",
        include_header: bool = True,
        catalog: bool = True,
    ) -> None:
        if include_header:
            self.write_json_contract(service, ops, header_extra)
        self.write(
            f"core/services/{service}/src/{service}_dispatch.c",
            f"#include <stdint.h>\n"
            f"int {service}_handle_request(int opcode, const bh_ipc_envelope_t *env) {{\n"
            f"    bharat_ipc_recv_envelope_ex(env);\n"
            f"    switch (opcode) {{\n{cases}\n    default: return -1;\n    }}\n"
            f"    {dispatcher_extra}\n"
            f"}}\n"
            f"{handlers}\n{helpers}\n",
        )
        if main_extra:
            self.write(f"core/services/{service}/main.c", main_extra)
        if catalog:
            self.write(
                "interface/contracts/services_catalog.yaml",
                "services:\n"
                f"  {service}:\n"
                f"    display_name: {service}\n"
                "    status: implemented\n",
            )


class IpcAuthorizationCoverageTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name) / "repo"
        self.root.mkdir()
        self.fixture = RepoFixture(self.root)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def report(self, service: str | None = None) -> dict:
        return cov.build_inventory(self.root, service)

    def ops(self, report: dict, symbol: str | None = None) -> list[dict]:
        items = report["operations"]
        if symbol is not None:
            items = [o for o in items if o["operation_symbol"] == symbol]
        return items

    def op(self, symbol: str, service: str = "demo") -> dict:
        report = self.report(service)
        found = [o for o in report["operations"] if o["operation_symbol"] == symbol]
        self.assertEqual(len(found), 1, msg=f"expected one {symbol}, got {found}")
        return found[0]

    def run_cli(self, *args: str) -> tuple[int, str, str]:
        out = io.StringIO()
        err = io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            code = cov.main(list(args))
        return code, out.getvalue(), err.getvalue()

    def base_read_fixture(self, extra_case: str = "", handler_extra: str = "",
                          dispatcher_extra: str = "", helpers: str = DEFAULT_AUTH_HELPER) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            f"    case DEMO_OP_READ:\n        return demo_handle_read(env);\n{extra_case}",
            "int demo_handle_read(const bh_ipc_envelope_t *env) {\n"
            "    if (env->sender_process_object_id == 0U) return -1;\n"
            "    if (env->authority_cap == 0U) return -1;\n"
            "    if (env->reply_send_cap == 0U) return -1;\n"
            "    return demo_authorize(env);\n"
            "}\n" + handler_extra,
            dispatcher_extra=dispatcher_extra,
            helpers=helpers,
        )

    # 1. Authorization call in a dispatcher/handler path
    def test_01_authorization_call_in_dispatcher_evidence(self) -> None:
        self.base_read_fixture()
        op = self.op("DEMO_OP_READ")
        self.assertEqual(op["opcode"], 1)
        self.assertEqual(op["handler"], "demo_handle_read")
        self.assertEqual(op["evidence"]["authorization_mechanism_found"]["status"], "EVIDENCE_FOUND")
        calls = [c["call"] for c in op["authorization_call_evidence"]]
        self.assertIn("bharat_cap_validate", calls)
        self.assertNotEqual(op["authorization_status"], "VERIFIED_SECURE")

    # 2. Authorization delegated to a helper
    def test_02_authorization_delegated_to_helper(self) -> None:
        self.base_read_fixture()
        op = self.op("DEMO_OP_READ")
        scopes = {c["call"]: c["scope"] for c in op["authorization_call_evidence"]}
        self.assertIn("bharat_cap_validate", scopes)
        self.assertTrue(any("helper" in scope or "forward" in scope for scope in scopes.values()))
        self.assertEqual(op["evidence"]["authorization_mechanism_found"]["status"], "EVIDENCE_FOUND")

    # 3. Authorization mentioned only in comments must not count
    def test_03_comments_only_authorization_is_ignored(self) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            "    case DEMO_OP_READ:\n        /* demo_authorize(env); bharat_cap_validate(); */\n"
            "        return demo_handle_read(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) {\n"
            "    // authorize_request(env); bharat_cap_validate(env->authority_cap);\n"
            "    return 0;\n}\n",
            helpers="// static int demo_authorize(void) { return 0; }\n",
        )
        op = self.op("DEMO_OP_READ")
        self.assertEqual(op["authorization_status"], "UNKNOWN")
        self.assertEqual(op["authorization_call_evidence"], [])

    # 4. Unused authorization function is reported, not credited
    def test_04_unused_authorization_function(self) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            "    case DEMO_OP_READ:\n        return demo_handle_read(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) {\n    return 0;\n}\n",
            helpers="int demo_authorize(const bh_ipc_envelope_t *env) {\n"
                    "    return bharat_cap_validate(env->authority_cap, BHARAT_CAP_OBJ_SERVICE, 0, BHARAT_CAP_RIGHT_READ);\n}\n",
        )
        report = self.report("demo")
        service = report["services"][0]
        self.assertIn("demo_authorize", [u["function"] for u in service["unused_authorization_functions"]])
        self.assertIn("UNUSED_AUTHORIZATION_FUNCTION", [f["code"] for f in report["findings"]])
        self.assertEqual(self.op("DEMO_OP_READ")["authorization_status"], "UNKNOWN")

    # 5. Conditional authorization requires review
    def test_05_conditional_authorization(self) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            "    case DEMO_OP_READ:\n        if (env->flags & 1U) { demo_authorize(env); }\n"
            "        return demo_handle_read(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) {\n    return 0;\n}\n",
        )
        op = self.op("DEMO_OP_READ")
        self.assertEqual(op["authorization_status"], "REVIEW_REQUIRED")
        self.assertTrue(op["evidence"]["authorization_mechanism_found"]["conditional_control_flow"])

    # 6. Multiple IPC operations
    def test_06_multiple_operations(self) -> None:
        self.base_read_fixture(extra_case=(
            "    case DEMO_OP_WRITE:\n        return demo_handle_write(env);\n"
        ))
        self.fixture.write_json_contract("demo", {"DEMO_OP_READ": 1, "DEMO_OP_WRITE": 2})
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1, "DEMO_OP_WRITE": 2},
            "    case DEMO_OP_READ:\n        return demo_handle_read(env);\n"
            "    case DEMO_OP_WRITE:\n        return demo_handle_write(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) { return demo_authorize(env); }\n"
            "int demo_handle_write(const bh_ipc_envelope_t *env) { return demo_authorize(env); }\n",
        )
        report = self.report("demo")
        self.assertEqual(report["summary"]["operation_count"], 2)
        self.assertEqual({o["operation_symbol"] for o in report["operations"]},
                         {"DEMO_OP_READ", "DEMO_OP_WRITE"})

    # 7. Missing operation handler
    def test_07_missing_operation_handler(self) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            "    case DEMO_OP_READ:\n        break;\n",
        )
        op = self.op("DEMO_OP_READ")
        self.assertIsNone(op["handler"])
        report = self.report("demo")
        self.assertIn("MISSING_OPERATION_HANDLER", [f["code"] for f in report["findings"]])
        self.assertEqual(op["authorization_status"], "UNKNOWN")

    # 8. Unresolved opcode
    def test_08_unresolved_opcode(self) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            "    case DEMO_OP_UNDEFINED:\n        return demo_handle_read(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) { return 0; }\n",
            helpers="",
        )
        op = self.op("DEMO_OP_UNDEFINED")
        self.assertIsNone(op["opcode"])
        self.assertEqual(op["opcode_resolution_status"], "UNRESOLVED")
        report = self.report("demo")
        self.assertTrue(any(p["kind"] == "unresolved_opcode" for p in report["unresolved_dispatch_paths"]))

    # 9. Duplicate opcode within one namespace
    def test_09_duplicate_opcode_same_namespace(self) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_A": 1, "DEMO_OP_B": 1},
            "    case DEMO_OP_A:\n        return demo_handle_a(env);\n"
            "    case DEMO_OP_B:\n        return demo_handle_b(env);\n",
            "int demo_handle_a(const bh_ipc_envelope_t *env) { return 0; }\n"
            "int demo_handle_b(const bh_ipc_envelope_t *env) { return 0; }\n",
            helpers="",
        )
        report = self.report("demo")
        self.assertEqual(len(report["duplicate_opcodes"]), 1)
        dup = report["duplicate_opcodes"][0]
        self.assertEqual(dup["opcode"], 1)
        self.assertEqual(dup["operation_symbols"], ["DEMO_OP_A", "DEMO_OP_B"])
        self.assertEqual(dup["status"], "REVIEW_REQUIRED")

    # 10. Same opcode in separate valid namespaces is not duplicate
    def test_10_same_opcode_separate_namespaces(self) -> None:
        for svc in ("demo_a", "demo_b"):
            self.fixture.add_service(
                svc,
                {f"{svc.upper()}_OP_READ": 1},
                f"    case {svc.upper()}_OP_READ:\n        return {svc}_handle_read(env);\n",
                f"int {svc}_handle_read(const bh_ipc_envelope_t *env) {{ return 0; }}\n",
                helpers="",
            )
        self.fixture.write(
            "interface/contracts/services_catalog.yaml",
            "services:\n  demo_a: {display_name: A, status: implemented}\n"
            "  demo_b: {display_name: B, status: implemented}\n",
        )
        report = self.report()
        self.assertEqual(report["duplicate_opcodes"], [])
        self.assertEqual(len(self.ops(report)), 2)

    # 11. Explicit documented public operation exemption
    def test_11_documented_public_operation(self) -> None:
        self.base_read_fixture()
        self.fixture.write("docs/public-operations.md", "demo DEMO_OP_READ is a documented public operation.\n")
        self.fixture.write(
            "interface/contracts/ipc_authorization_policy.yaml",
            "documented_public_operations:\n"
            "  - service: demo\n"
            "    operation_symbol: DEMO_OP_READ\n"
            "    authority: docs/public-operations.md\n"
            "    reason: accepted public contract\n",
        )
        op = self.op("DEMO_OP_READ")
        self.assertTrue(op["documented_public_operation"])
        self.assertEqual(op["authorization_status"], "DOCUMENTED_EXEMPTION")
        self.assertEqual(op["manual_review_requirement"], "DOCUMENTED_EXEMPTION")

    # 12. Policy entry without an authority document does not create an exemption
    def test_12_policy_authority_missing_does_not_exempt(self) -> None:
        self.base_read_fixture()
        self.fixture.write(
            "interface/contracts/ipc_authorization_policy.yaml",
            "documented_public_operations:\n"
            "  - service: demo\n"
            "    operation_symbol: DEMO_OP_READ\n"
            "    authority: docs/missing-policy.md\n",
        )
        op = self.op("DEMO_OP_READ")
        self.assertFalse(op["documented_public_operation"])
        self.assertNotEqual(op["authorization_status"], "DOCUMENTED_EXEMPTION")

    # 13. Production resolver registration
    def test_13_production_resolver(self) -> None:
        self.base_read_fixture()
        self.fixture.write(
            "core/services/demo/main.c",
            "void demo_main(void) { bharat_cap_register_authority_resolver(demo_env_resolver); }\n",
        )
        service = self.report("demo")["services"][0]
        self.assertEqual(service["resolver_evidence"]["status"], "EVIDENCE_FOUND")
        self.assertTrue(service["resolver_evidence"]["production"])
        self.assertEqual(service["resolver_evidence"]["production"][0]["resolver"], "demo_env_resolver")

    # 14. Test-only resolver is distinguished from production resolver
    def test_14_test_only_resolver(self) -> None:
        self.base_read_fixture()
        self.fixture.write(
            "quality/tests/host/demo/test_demo.c",
            "void test_register(void) { bharat_cap_register_authority_resolver(mock_envelope_resolver); }\n",
        )
        service = self.report("demo")["services"][0]
        res = service["resolver_evidence"]
        self.assertEqual(res["production"], [])
        self.assertEqual(res["status"], "UNKNOWN")
        self.assertEqual(res["host_test_resolver_status"], "EVIDENCE_FOUND")
        self.assertEqual(res["host_test_resolver"][0]["resolver"], "mock_envelope_resolver")

    # 15. Capability rights and type evidence
    def test_15_capability_rights_evidence(self) -> None:
        self.base_read_fixture()
        op = self.op("DEMO_OP_READ")
        self.assertEqual(op["evidence"]["required_rights"]["status"], "EVIDENCE_FOUND")
        self.assertIn("BHARAT_CAP_RIGHT_READ", op["evidence"]["required_rights"]["details"])
        self.assertEqual(op["evidence"]["capability_type_requirements"]["status"], "EVIDENCE_FOUND")
        self.assertIn("BHARAT_CAP_OBJ_SERVICE", op["evidence"]["capability_type_requirements"]["details"])

    # The kernel's comparison of two capabilities, in a helper
    def test_15b_kernel_object_check(self) -> None:
        self.base_read_fixture(helpers="""
static bool demo_same(uint32_t presented) {
    return ipc_same_object(g_own_cap, presented, BH_CAP_RIGHT_ENDPOINT_SEND);
}
int demo_authorize(const bh_ipc_envelope_t *env) {
    return demo_same(env->request_cap) ? 0 : -1;
}
""")
        op = self.op("DEMO_OP_READ")
        evidence = op["evidence"]
        self.assertIn("ipc_same_object", [c["call"] for c in op["authorization_call_evidence"]])
        self.assertIn("BH_CAP_RIGHT_ENDPOINT_SEND", evidence["required_rights"]["details"])
        self.assertIn("ipc_same_object", evidence["capability_type_requirements"]["details"])

    # 16. Missing ownership evidence
    def test_16_missing_ownership_evidence(self) -> None:
        self.base_read_fixture()
        op = self.op("DEMO_OP_READ")
        self.assertEqual(op["evidence"]["resource_ownership"]["status"], "UNKNOWN")

    # 17. Ownership evidence present
    def test_17_ownership_evidence_present(self) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            "    case DEMO_OP_READ:\n        return demo_handle_read(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) {\n"
            "    if (demo_obj->owner_process_id != env->sender_process_object_id) return -1;\n"
            "    return demo_authorize(env);\n}\n",
        )
        op = self.op("DEMO_OP_READ")
        self.assertEqual(op["evidence"]["resource_ownership"]["status"], "EVIDENCE_FOUND")
        self.assertIn("owner_process_id", op["evidence"]["resource_ownership"]["details"])

    # 18. Authenticated sender provenance
    def test_18_authenticated_sender_provenance(self) -> None:
        self.base_read_fixture()
        op = self.op("DEMO_OP_READ")
        self.assertEqual(op["evidence"]["sender_identity_provenance"]["status"], "EVIDENCE_FOUND")
        self.assertIn("sender_process_object_id", op["evidence"]["sender_identity_provenance"]["details"])

    # 19. Reply capability versus resource authority
    def test_19_reply_vs_resource_authority(self) -> None:
        self.base_read_fixture()
        op = self.op("DEMO_OP_READ")
        self.assertEqual(op["evidence"]["reply_vs_resource_authority"]["status"], "EVIDENCE_FOUND")

    # 20. Reply capability used as authority is flagged for review
    def test_20_reply_capability_misused_as_authority(self) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            "    case DEMO_OP_READ:\n        return demo_handle_read(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) {\n"
            "    if (env->reply_send_cap == 0U) return -1;\n"
            "    return demo_authorize_cap(env, env->reply_send_cap);\n}\n",
            helpers="int demo_authorize_cap(const bh_ipc_envelope_t *env, uint64_t cap) {\n"
                    "    return bharat_cap_validate(cap, BHARAT_CAP_OBJ_SERVICE, env->sender_process_object_id, BHARAT_CAP_RIGHT_READ);\n}\n",
        )
        op = self.op("DEMO_OP_READ")
        self.assertEqual(op["evidence"]["reply_vs_resource_authority"]["status"], "REVIEW_REQUIRED")
        self.assertEqual(op["authorization_status"], "REVIEW_REQUIRED")

    # 21. Unsupported indirect dispatch is recorded explicitly
    def test_21_unsupported_indirect_dispatch(self) -> None:
        self.fixture.write(
            "core/services/demo/src/demo_dispatch.c",
            "int demo_dispatch_request(int opcode, void *req, void *res) {\n"
            "    const struct demo_desc *desc = find_desc(opcode);\n"
            "    return desc->handler(req, res);\n}\n",
        )
        report = self.report("demo")
        service = report["services"][0]
        self.assertTrue(service.get("unsupported_patterns"))
        self.assertTrue(any(p["kind"] == "indirect_dispatch" for p in service["unsupported_patterns"]))
        self.assertTrue(report["unresolved_dispatch_paths"])

    # 22. Bounded handling of recursive helpers terminates and keeps evidence
    def test_22_bounded_recursive_helpers(self) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            "    case DEMO_OP_READ:\n        return demo_handle_read(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) { return helper_a(env); }\n"
            "int helper_a(const bh_ipc_envelope_t *env) { return helper_b(env); }\n"
            "int helper_b(const bh_ipc_envelope_t *env) {\n"
            "    if (env->flags == 99U) return helper_a(env);\n"
            "    return bharat_cap_validate(env->authority_cap, BHARAT_CAP_OBJ_SERVICE, env->sender_process_object_id, BHARAT_CAP_RIGHT_READ);\n}\n",
            helpers="",
        )
        op = self.op("DEMO_OP_READ")
        self.assertIn("bharat_cap_validate", [c["call"] for c in op["authorization_call_evidence"]])

    # 23. Missing contract file is reflected in status
    def test_23_missing_contract_file(self) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            "    case DEMO_OP_READ:\n        return demo_handle_read(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) { return 0; }\n",
            include_header=False,
            helpers="",
            catalog=False,
        )
        report = self.report("demo")
        self.assertIn("contract_status", report["services"][0])
        self.assertNotEqual(report["services"][0]["contract_status"], "EVIDENCE_FOUND")
        self.assertEqual(self.op("DEMO_OP_READ")["authorization_contract_status"], "UNKNOWN")

    # 24. Unknown authorization status when no evidence exists
    def test_24_unknown_authorization_status(self) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            "    case DEMO_OP_READ:\n        return demo_handle_read(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) { return 0; }\n",
            helpers="",
        )
        op = self.op("DEMO_OP_READ")
        self.assertEqual(op["authorization_status"], "UNKNOWN")
        self.assertEqual(op["manual_review_requirement"], "REVIEW_REQUIRED")

    # 25. Comparison reports added operations
    def test_25_compare_added_operation(self) -> None:
        self.base_read_fixture()
        before = self.report("demo")
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1, "DEMO_OP_ADDED": 2},
            "    case DEMO_OP_READ:\n        return demo_handle_read(env);\n"
            "    case DEMO_OP_ADDED:\n        return demo_handle_added(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) { return demo_authorize(env); }\n"
            "int demo_handle_added(const bh_ipc_envelope_t *env) { return 0; }\n",
        )
        after = self.report("demo")
        result = cov.compare_inventories(before, after)
        self.assertFalse(result["comparison"]["identical"])
        self.assertEqual([o["operation_symbol"] for o in result["comparison"]["added_operations"]],
                         ["DEMO_OP_ADDED"])
        self.assertTrue(result["classification"]["findings_require_human_review"])

    # 26. Comparison reports removed authorization-call evidence
    def test_26_compare_removed_authorization_evidence(self) -> None:
        self.base_read_fixture()
        before = self.report("demo")
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            "    case DEMO_OP_READ:\n        return demo_handle_read(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) { return 0; }\n",
            helpers="",
        )
        after = self.report("demo")
        result = cov.compare_inventories(before, after)
        changed = result["comparison"]["changed_authorization_call_evidence"]
        self.assertEqual(len(changed), 1)
        self.assertEqual(changed[0]["before_status"], "EVIDENCE_FOUND")
        self.assertEqual(changed[0]["after_status"], "UNKNOWN")
        self.assertTrue(changed[0]["requires_human_review"])

    # 27. Comparison reports changed opcodes and resolver evidence
    def test_27_compare_changed_opcode_and_resolver(self) -> None:
        self.base_read_fixture()
        self.fixture.write(
            "core/services/demo/main.c",
            "void demo_main(void) { bharat_cap_register_authority_resolver(demo_env_resolver); }\n",
        )
        before = self.report("demo")
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 9},
            "    case DEMO_OP_READ:\n        return demo_handle_read(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) { return demo_authorize(env); }\n",
        )
        (self.root / "core/services/demo/main.c").unlink()
        after = self.report("demo")
        result = cov.compare_inventories(before, after)
        comp = result["comparison"]
        self.assertEqual(comp["changed_opcode_assignments"][0]["before_opcode"], 1)
        self.assertEqual(comp["changed_opcode_assignments"][0]["after_opcode"], 9)
        self.assertEqual(len(comp["changed_resolver_registration_evidence"]), 1)

    # 28. Comparison can show changed public-operation classification
    def test_28_compare_changed_public_classification(self) -> None:
        self.base_read_fixture()
        before = self.report("demo")
        self.fixture.write("docs/public.md", "demo DEMO_OP_READ public\n")
        self.fixture.write(
            "interface/contracts/ipc_authorization_policy.yaml",
            "documented_public_operations:\n"
            "  - service: demo\n"
            "    operation_symbol: DEMO_OP_READ\n"
            "    authority: docs/public.md\n",
        )
        after = self.report("demo")
        result = cov.compare_inventories(before, after)
        changed = result["comparison"]["changed_public_operation_classification"]
        self.assertEqual(len(changed), 1)
        self.assertFalse(changed[0]["before_public"])
        self.assertTrue(changed[0]["after_public"])

    # 29. Deterministic JSON output for two identical runs
    def test_29_deterministic_json_output(self) -> None:
        self.base_read_fixture()
        out1 = Path(self._tmp.name) / "one.json"
        out2 = Path(self._tmp.name) / "two.json"
        code1, _, err1 = self.run_cli("--repo-root", str(self.root), "report", "--format", "json", "--output", str(out1))
        code2, _, err2 = self.run_cli("--repo-root", str(self.root), "report", "--format", "json", "--output", str(out2))
        self.assertEqual(code1, 0, msg=err1)
        self.assertEqual(code2, 0, msg=err2)
        self.assertEqual(out1.read_bytes(), out2.read_bytes())

    # 30. Markdown report generation includes limitations/source references
    def test_30_markdown_report_and_service_filter(self) -> None:
        self.base_read_fixture()
        code, stdout, stderr = self.run_cli("--repo-root", str(self.root), "report", "--format", "markdown", "--service", "demo")
        self.assertEqual(code, 0, msg=stderr)
        self.assertIn("# IPC Authorization and Capability Evidence Report", stdout)
        self.assertIn("DEMO_OP_READ", stdout)
        self.assertIn("NOT_RUN", stdout)
        self.assertIn("This report is static evidence.", stdout)

    # 31. Malformed input fails with exit code 2
    def test_31_malformed_input_exit_code(self) -> None:
        self.base_read_fixture()
        self.fixture.write("interface/contracts/implementation_maturity.json", "{not-json")
        code, _, err = self.run_cli("--repo-root", str(self.root), "report", "--format", "json")
        self.assertEqual(code, 2)
        self.assertIn("malformed", err.lower())
        self.fixture.write("interface/contracts/implementation_maturity.json", '{"implementations": []}\n')
        bad = Path(self._tmp.name) / "bad.json"
        bad.write_text("{not-json", encoding="utf-8")
        code, _, err = self.run_cli("compare", "--before", str(bad), "--after", str(bad))
        self.assertEqual(code, 2)

    # 32. Compare exit codes: identical 0, differences 1, missing input 2
    def test_32_compare_exit_codes(self) -> None:
        self.base_read_fixture()
        report = self.report("demo")
        paths = []
        for i in range(2):
            p = Path(self._tmp.name) / f"report{i}.json"
            p.write_text(json.dumps(report), encoding="utf-8")
            paths.append(p)
        code, _, _ = self.run_cli("compare", "--before", str(paths[0]), "--after", str(paths[1]), "--format", "json")
        self.assertEqual(code, 0)
        changed = copy.deepcopy(report)
        changed["operations"][0]["opcode"] = 42
        changed_path = Path(self._tmp.name) / "changed.json"
        changed_path.write_text(json.dumps(changed), encoding="utf-8")
        code, _, _ = self.run_cli("compare", "--before", str(paths[0]), "--after", str(changed_path), "--format", "json")
        self.assertEqual(code, 1)
        code, _, _ = self.run_cli("compare", "--before", str(paths[0]), "--after", str(Path(self._tmp.name) / "missing.json"))
        self.assertEqual(code, 2)

    # 33. Unsupported case label is recorded explicitly
    def test_33_unsupported_case_label_recorded(self) -> None:
        self.fixture.add_service(
            "demo",
            {"DEMO_OP_READ": 1},
            "    case DEMO_OP_READ ... 3:\n        return demo_handle_read(env);\n",
            "int demo_handle_read(const bh_ipc_envelope_t *env) { return 0; }\n",
            helpers="",
        )
        report = self.report("demo")
        service = report["services"][0]
        self.assertTrue(any(p["kind"] == "unsupported_case_label" for p in service.get("unsupported_patterns", [])))

    # 34. Actual repository service inventory generation
    def test_34_actual_repository_service_inventory(self) -> None:
        repo_root = Path(__file__).resolve().parents[3]
        report = cov.build_inventory(repo_root)
        names = {s["service"] for s in report["services"]}
        for expected in ("namesvc", "process_manager", "servicemgr", "vm_manager", "devmgr"):
            self.assertIn(expected, names)
            service = next(s for s in report["services"] if s["service"] == expected)
            self.assertGreater(service["operation_count"], 0, msg=expected)
            for op in service["operations"]:
                self.assertNotIn(op["authorization_status"], {"VERIFIED_SECURE", "SECURE", "VERIFIED"})
        namesvc = next(s for s in report["services"] if s["service"] == "namesvc")
        self.assertEqual(namesvc["unused_authorization_functions"], [])
        register = next(o for o in namesvc["operations"] if o["operation_symbol"] == "BHARAT_NAMESVC_OP_REGISTER")
        self.assertIn("ipc_same_object", [c["call"] for c in register["authorization_call_evidence"]])
        devmgr = next(s for s in report["services"] if s["service"] == "devmgr")
        self.assertTrue(all(o["authorization_status"] != "VERIFIED_SECURE" for o in devmgr["operations"]))
        self.assertEqual(report["summary"]["guest_execution_evidence"], "NOT_RUN")
        self.assertEqual(report["summary"]["hardware_execution_evidence"], "NOT_RUN")


if __name__ == "__main__":
    unittest.main()
