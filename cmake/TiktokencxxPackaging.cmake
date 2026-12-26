# CPack: `cpack --config CPackConfig.cmake` for the binary package and
# `cpack --config CPackSourceConfig.cmake` for the source archive.
set(CPACK_PACKAGE_NAME "tiktokencxx")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_RESOURCE_FILE_README "${PROJECT_SOURCE_DIR}/README.md")
set(CPACK_PACKAGE_CHECKSUM SHA256)
set(CPACK_VERBATIM_VARIABLES ON)

if(NOT DEFINED CPACK_GENERATOR)
    if(WIN32)
        set(CPACK_GENERATOR ZIP)
    else()
        set(CPACK_GENERATOR TGZ)
    endif()
endif()
if(NOT DEFINED CPACK_SOURCE_GENERATOR)
    set(CPACK_SOURCE_GENERATOR TGZ;ZIP)
endif()

# CPack matches absolute paths: ignore build trees and dot directories inside
# the source tree only, so a checkout under e.g. /home/me/.src still packages.
string(REGEX REPLACE [[([][+.*^$()|?\\])]] [[\\\1]] tiktokencxx_source_pattern
    "${PROJECT_SOURCE_DIR}")
set(CPACK_SOURCE_IGNORE_FILES
    "^${tiktokencxx_source_pattern}/(.*/)?(build[^/]*|[.][^/]+|__pycache__)/"
    "/[.]git$" "CMakeUserPresets[.]json$" "[.]zip$" "[.]tar[.]gz$" "[.]pyc$")

include(CPack)
