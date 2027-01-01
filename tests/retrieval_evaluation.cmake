# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

file(SHA256 "${bundle_zip}" observed)
if(NOT observed STREQUAL "bf72550f2d552ef538508a73e94d048b43b823ffa6d0e418017fe772fd7d24e7")
    message(FATAL_ERROR "Unexpected Plan A x64 archive SHA-256: ${observed}")
endif()
file(MAKE_DIRECTORY "${test_dir}")
file(ARCHIVE_EXTRACT INPUT "${bundle_zip}" DESTINATION "${test_dir}")
execute_process(COMMAND "${test_exe}" ${test_inputs} "${test_dir}"
    RESULT_VARIABLE result TIMEOUT 135)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "SDK retrieval evaluation failed: ${result}")
endif()
