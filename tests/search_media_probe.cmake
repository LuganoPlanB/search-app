# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

file(MAKE_DIRECTORY "${scratch}")
get_filename_component(extension "${fixture}" EXT)
file(SHA256 "${fixture}" digest)
file(SIZE "${fixture}" bytes)
foreach(mode IN ITEMS production preview overflow)
    file(COPY_FILE "${fixture}" "${scratch}/${mode}${extension}" ONLY_IF_DIFFERENT)
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "HF_TOKEN=synthetic-secret" "HF_HUB_OFFLINE=0"
    "${driver}" probe "${scratch}" "${extension}" "${bytes}" "${digest}"
    RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "Media capability contract failed: ${result}")
endif()
