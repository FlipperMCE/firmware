cmake_minimum_required(VERSION 3.12)

find_package(Git QUIET)

set(FLIPPERMCE_VERSION "None")
set(FLIPPERMCE_COMMIT "None")
set(FLIPPERMCE_BRANCH "None")

# .git can be a directory or a gitfile in a linked worktree. Use it explicitly
# so an exported source tree inside another checkout doesn't inherit its version.
if(Git_FOUND AND EXISTS "${SCRIPT_WORKING_DIR}/.git")
    set(ENV{GIT_NO_LAZY_FETCH} "1")
    execute_process(COMMAND "${GIT_EXECUTABLE}" --git-dir=.git rev-parse --short HEAD
                    WORKING_DIRECTORY "${SCRIPT_WORKING_DIR}"
                    OUTPUT_VARIABLE git_commit RESULT_VARIABLE git_commit_result
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(git_commit_result STREQUAL "0")
        set(FLIPPERMCE_COMMIT "${git_commit}")
        set(FLIPPERMCE_VERSION "nightly")
        execute_process(COMMAND "${GIT_EXECUTABLE}" --git-dir=.git describe --tags --exact-match HEAD
                                --exclude=latest --exclude=nightly
                        WORKING_DIRECTORY "${SCRIPT_WORKING_DIR}"
                        OUTPUT_VARIABLE git_tag RESULT_VARIABLE git_tag_result
                        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(git_tag_result STREQUAL "0")
            set(FLIPPERMCE_VERSION "${git_tag}")
        endif()
        execute_process(COMMAND "${GIT_EXECUTABLE}" --git-dir=.git rev-parse --abbrev-ref HEAD
                        WORKING_DIRECTORY "${SCRIPT_WORKING_DIR}"
                        OUTPUT_VARIABLE git_branch RESULT_VARIABLE git_branch_result
                        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(git_branch_result STREQUAL "0")
            set(FLIPPERMCE_BRANCH "${git_branch}")
        endif()
    endif()
endif()

foreach(field IN ITEMS FLIPPERMCE_VERSION FLIPPERMCE_COMMIT FLIPPERMCE_BRANCH VARIANT)
    string(REPLACE "\\" "\\\\" ${field} "${${field}}")
    string(REPLACE "\"" "\\\"" ${field} "${${field}}")
    string(REPLACE "?" "\\?" ${field} "${${field}}")
    string(REPLACE "\r" "\\r" ${field} "${${field}}")
    string(REPLACE "\n" "\\n" ${field} "${${field}}")
    string(REPLACE "\t" "\\t" ${field} "${${field}}")
endforeach()

# Recheck metadata on each build, but keep the generated file's mtime if unchanged.
configure_file("${SCRIPT_TEMPLATE}" "${SCRIPT_OUTPUT_FILE}" @ONLY)
