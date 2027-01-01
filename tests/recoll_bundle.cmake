# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

file(SHA256 "${bundle_zip}" observed)
if(NOT observed STREQUAL "bf72550f2d552ef538508a73e94d048b43b823ffa6d0e418017fe772fd7d24e7")
    message(FATAL_ERROR "Unexpected Plan A x64 archive SHA-256: ${observed}")
endif()
file(REMOVE_RECURSE "${test_dir}")
file(MAKE_DIRECTORY "${test_dir}/client" "${test_dir}/void")
file(ARCHIVE_EXTRACT INPUT "${bundle_zip}" DESTINATION "${test_dir}/relocated bundle")
file(COPY "${test_exe}" "${sdk_dll}" "${ffssw_dll}" DESTINATION "${test_dir}/client")
get_filename_component(exe "${test_exe}" NAME)
if(case STREQUAL "retrieval")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=${test_dir}/void"
        "${test_dir}/relocated bundle/Share/filters/python/python.exe" -B
        "${CMAKE_CURRENT_LIST_DIR}/recoll_retrieval.py" "${test_dir}" "${test_dir}/client/${exe}"
        "${semantic_runtime}" "${semantic_e5}"
        WORKING_DIRECTORY "${test_dir}/void" RESULT_VARIABLE result)
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "Recoll retrieval test failed: ${result}")
    endif()
    return()
endif()
if(case STREQUAL "recovery")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=${test_dir}/void"
        "${test_dir}/relocated bundle/Share/filters/python/python.exe" -B
        "${CMAKE_CURRENT_LIST_DIR}/recoll_recovery.py" "${test_dir}" "${test_dir}/client/${exe}"
        WORKING_DIRECTORY "${test_dir}/void" RESULT_VARIABLE result)
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "Recoll recovery test failed: ${result}")
    endif()
    return()
endif()
if(case STREQUAL "sync")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=${test_dir}/void"
        "${test_dir}/client/${exe}" sync "${test_dir}"
        WORKING_DIRECTORY "${test_dir}/void" RESULT_VARIABLE result)
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "Recoll inventory sync test failed: ${result}")
    endif()
    return()
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    "PATH=${test_dir}/void" "RECOLL_CONFDIR=${test_dir}/void" "RECOLL_DATADIR=${test_dir}/void"
    "PYTHONPATH=${test_dir}/void" "${test_dir}/client/${exe}" "${test_dir}"
    WORKING_DIRECTORY "${test_dir}/void" RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "Recoll profile test failed: ${result}")
endif()

foreach(profile IN ITEMS first second)
    file(READ "${test_dir}/${profile} report.json" report)
    string(JSON schema GET "${report}" schema)
    string(JSON architecture GET "${report}" architecture)
    string(JSON machine GET "${report}" machine)
    if(NOT schema EQUAL 1 OR NOT architecture STREQUAL "x86_64" OR NOT machine STREQUAL "0x8664")
        message(FATAL_ERROR "Unexpected capability schema or PE architecture for ${profile}")
    endif()
    string(JSON pack_count LENGTH "${report}" packs)
    math(EXPR last "${pack_count} - 1")
    set(core_working OFF)
    set(absent_overlays "")
    foreach(index RANGE ${last})
        string(JSON id GET "${report}" packs ${index} id)
        string(JSON integrity GET "${report}" packs ${index} integrity)
        string(JSON state GET "${report}" packs ${index} state)
        if(id STREQUAL "core" AND integrity STREQUAL "verified" AND state STREQUAL "working")
            set(core_working ON)
        elseif(id MATCHES "^(chm|djvu|ocr|wordperfect)$" AND integrity STREQUAL "missing" AND state STREQUAL "unavailable")
            list(APPEND absent_overlays "${id}")
        endif()
    endforeach()
    list(SORT absent_overlays)
    if(NOT core_working OR NOT absent_overlays STREQUAL "chm;djvu;ocr;wordperfect")
        message(FATAL_ERROR "Expected working core and absent optional overlays for ${profile}")
    endif()
endforeach()
