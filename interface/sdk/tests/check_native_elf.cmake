# Check that a built NATIVE example is a genuine freestanding ELF of the SDK target architecture.
if(NOT DEFINED PYTHON_EXECUTABLE OR NOT DEFINED REPO_ROOT OR NOT DEFINED EXPECTED_ARCH OR NOT DEFINED EXECUTABLE)
    message(FATAL_ERROR "check_native_elf requires PYTHON_EXECUTABLE, REPO_ROOT, EXPECTED_ARCH and EXECUTABLE")
endif()
if(NOT EXISTS "${EXECUTABLE}")
    message(FATAL_ERROR "NATIVE executable was not produced: ${EXECUTABLE}")
endif()
execute_process(COMMAND "${PYTHON_EXECUTABLE}" -c
    "import sys; from pathlib import Path; sys.path.insert(0, sys.argv[1]); from tools.sdk.sdk_checks import inspect_elf_identity_bytes; result = inspect_elf_identity_bytes(Path(sys.argv[2]).read_bytes()); assert result['valid'] and result['architecture'] == sys.argv[3], result"
    "${REPO_ROOT}" "${EXECUTABLE}" "${EXPECTED_ARCH}"
    RESULT_VARIABLE _elf_result OUTPUT_VARIABLE _elf_out ERROR_VARIABLE _elf_err)
if(NOT _elf_result EQUAL 0)
    message(FATAL_ERROR "NATIVE ELF identity check failed for ${EXECUTABLE}:\n${_elf_out}\n${_elf_err}")
endif()
