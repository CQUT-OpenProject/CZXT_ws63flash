if(NOT DEFINED WS63FLASH OR NOT DEFINED WORK_DIR)
  message(FATAL_ERROR "missing test tool paths")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

string(ASCII 26 13 10 65 66 67 68 69 70 payload_bytes)
file(WRITE "${WORK_DIR}/payload.bin" "${payload_bytes}")
file(WRITE "${WORK_DIR}/loader.bin" "loader-binary-content")
file(WRITE "${WORK_DIR}/extra.bin" "extra-image-data-123")
file(WRITE "${WORK_DIR}/extra2.bin" "second-extra-image")
file(SIZE "${WORK_DIR}/payload.bin" payload_len)
file(SIZE "${WORK_DIR}/loader.bin" loader_len)
file(SIZE "${WORK_DIR}/extra.bin" extra_len)
file(READ "${WORK_DIR}/payload.bin" payload_hex HEX)

execute_process(
  COMMAND "${WS63FLASH}" build "${WORK_DIR}/loader.bin"
          "${WORK_DIR}/payload.bin@0x200000"
          --out "${WORK_DIR}/base.fwpkg"
  RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "ws63flash build failed: ${rc}")
endif()

file(SIZE "${WORK_DIR}/base.fwpkg" base_size)
math(EXPR expected_base "12 + 2 * 52 + ${loader_len} + ${payload_len}")
if(NOT base_size EQUAL expected_base)
  message(FATAL_ERROR "unexpected base package size: ${base_size} != ${expected_base}")
endif()

file(READ "${WORK_DIR}/base.fwpkg" base_hex HEX)
string(SUBSTRING "${base_hex}" 0 8 magic_hex)
if(NOT magic_hex STREQUAL "dfadbeef")
  message(FATAL_ERROR "wrong fwpkg magic: ${magic_hex}")
endif()
string(FIND "${base_hex}" "${payload_hex}" payload_pos)
if(payload_pos EQUAL -1)
  message(FATAL_ERROR "binary payload was not preserved by build")
endif()

execute_process(
  COMMAND "${WS63FLASH}" inject "${WORK_DIR}/base.fwpkg"
          "${WORK_DIR}/extra.bin@0x202000"
          --out "${WORK_DIR}/injected.fwpkg"
  RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "ws63flash inject failed: ${rc}")
endif()

file(SIZE "${WORK_DIR}/injected.fwpkg" injected_size)
math(EXPR expected_injected "${expected_base} + 52 + ${extra_len}")
if(NOT injected_size EQUAL expected_injected)
  message(FATAL_ERROR "unexpected injected package size: ${injected_size} != ${expected_injected}")
endif()

# Re-injecting exercises CRC, table offsets and header.len checks on the
# generated output.
execute_process(
  COMMAND "${WS63FLASH}" inject "${WORK_DIR}/injected.fwpkg"
          "${WORK_DIR}/extra2.bin@0x204000"
          --out "${WORK_DIR}/reinjected.fwpkg"
  RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "ws63flash could not re-parse injected output: ${rc}")
endif()

# In-place output is refused rather than truncating the source package.
execute_process(
  COMMAND "${WS63FLASH}" inject "${WORK_DIR}/base.fwpkg"
          "${WORK_DIR}/extra.bin@0x202000"
          -o "${WORK_DIR}/base.fwpkg"
  RESULT_VARIABLE rc)
if(rc EQUAL 0)
  message(FATAL_ERROR "ws63flash allowed unsafe in-place overwrite")
endif()

execute_process(
  COMMAND "${WS63FLASH}" sign -o "${WORK_DIR}/payload.signed"
          "${WORK_DIR}/payload.bin"
  RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "ws63flash sign failed: ${rc}")
endif()

file(SIZE "${WORK_DIR}/payload.signed" signed_size)
math(EXPR aligned_payload "(((${payload_len} + 15) / 16) * 16)")
math(EXPR expected_signed "768 + ${aligned_payload}")
if(NOT signed_size EQUAL expected_signed)
  message(FATAL_ERROR "unexpected signed size: ${signed_size} != ${expected_signed}")
endif()

file(READ "${WORK_DIR}/payload.signed" signed_hex HEX)
string(SUBSTRING "${signed_hex}" 0 8 sign_magic)
if(NOT sign_magic STREQUAL "1e2d0f4b")
  message(FATAL_ERROR "wrong signing header magic: ${sign_magic}")
endif()
math(EXPR payload_hex_len "${payload_len} * 2")
math(EXPR payload_hex_offset "768 * 2")
string(SUBSTRING "${signed_hex}" ${payload_hex_offset} ${payload_hex_len} signed_payload)
if(NOT signed_payload STREQUAL payload_hex)
  message(FATAL_ERROR "ws63flash sign altered binary input bytes: ${signed_payload}")
endif()


function(check_cli expected pattern)
  execute_process(COMMAND "${WS63FLASH}" ${ARGN}
    WORKING_DIRECTORY "${WORK_DIR}" TIMEOUT 5
    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT "${status}" STREQUAL "${expected}" OR NOT "${out}${err}" MATCHES "${pattern}")
    message(FATAL_ERROR "${ARGN} returned ${status}: ${out} ${err}")
  endif()
endfunction()

file(SHA256 "${WORK_DIR}/payload.bin" digest)
check_cli(0 "${digest}" info base.fwpkg --json)
check_cli(0 "" extract base.fwpkg payload.bin --out unpacked)
file(SHA256 "${WORK_DIR}/unpacked/payload.bin" extracted)
if(NOT extracted STREQUAL digest OR EXISTS "${WORK_DIR}/unpacked/loader.bin")
  message(FATAL_ERROR "selective extraction mismatch")
endif()
check_cli(1 "payload.bin" extract base.fwpkg payload.bin --out unpacked)
check_cli(1 "No matching" extract base.fwpkg missing --out unpacked)
check_cli(0 "dry_run\":true" flash --dry-run base.fwpkg --json)
check_cli(0 "erase_size\":4096" write --dry-run loader.bin payload.bin@200000 --json)
check_cli(1 "protected" flash MISSING_PORT base.fwpkg --protect 200fff:1)
check_cli(0 "payload" flash --dry-run injected.fwpkg payload.bin --protect 202000:1000)
check_cli(1 "another image" write --dry-run loader.bin payload.bin@200000 extra.bin@200000)
check_cli(1 "Unaligned" write --dry-run loader.bin payload.bin@200001)
check_cli(1 "Chip erase" erase MISSING_PORT)
check_cli(1 "Chip erase" erase --dry-run --allow-chip-erase --protect 0:1)
check_cli(0 "CHIP" erase --dry-run --allow-chip-erase)
foreach(invalid --flash --write --erase --write-program --probe --list -f -e -w)
  check_cli(1 "Unknown command" ${invalid})
endforeach()
check_cli(1 "Invalid" flash --dry-run base.fwpkg --protect ffffffff:2)
check_cli(1 "Out of range" probe MISSING_PORT --retries 11)
check_cli(1 "Out of range" probe MISSING_PORT --timeout 0)
file(WRITE "${WORK_DIR}/layout.conf" "size=201000\nprotect=0:1000\n")
check_cli(0 "payload" flash --dry-run base.fwpkg --layout layout.conf)
check_cli(1 "capacity" flash --dry-run injected.fwpkg --layout layout.conf)
file(WRITE "${WORK_DIR}/layout.conf" "size=400000\nprotect=200fff:1\n")
check_cli(1 "protected" flash --dry-run base.fwpkg --layout layout.conf)
check_cli(0 "help" help)
check_cli(0 "1000000" help flash)
foreach(topic help list probe flash write erase info extract build inject sign)
  check_cli(0 "ws63flash ${topic}" help ${topic})
  check_cli(0 "ws63flash ${topic}" ${topic} --help)
endforeach()
check_cli(1 "Unknown command" help missing)
check_cli(1 "Usage" help flash extra)
message(STATUS "CLI tests passed")
