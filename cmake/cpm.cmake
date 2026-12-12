set(CPM_DOWNLOAD_VERSION 0.40.2) # Keep updated to latest version
set(CPM_DOWNLOAD_LOCATION "${LIB_DIR}/cpm/CPM_${CPM_DOWNLOAD_VERSION}.cmake")

get_filename_component(CPM_DOWNLOAD_LOCATION ${CPM_DOWNLOAD_LOCATION} ABSOLUTE)

function(download_cpm)
  message(STATUS "Downloading CPM.cmake to ${CPM_DOWNLOAD_LOCATION}")
  file(DOWNLOAD
       https://github.com/cpm-cmake/CPM.cmake/releases/download/v${CPM_DOWNLOAD_VERSION}/CPM.cmake
       ${CPM_DOWNLOAD_LOCATION}
       STATUS cpm_download_status
  )
  list(GET cpm_download_status 0 cpm_download_code)
  list(GET cpm_download_status 1 cpm_download_detail)
  if(NOT cpm_download_code EQUAL 0)
    # A silently-truncated/failed download leaves an empty CPM.cmake that
    # only fails later with a cryptic include error -- fail here instead.
    # (No EXPECTED_HASH: the upstream release has no published checksum to
    # pin against; re-derive one only from a verified source.)
    file(REMOVE ${CPM_DOWNLOAD_LOCATION})
    message(FATAL_ERROR
      "Failed to download CPM.cmake v${CPM_DOWNLOAD_VERSION} from "
      "https://github.com/cpm-cmake/CPM.cmake/releases/download/v${CPM_DOWNLOAD_VERSION}/CPM.cmake "
      "(status ${cpm_download_code}: ${cpm_download_detail})")
  endif()
endfunction()

if(NOT (EXISTS ${CPM_DOWNLOAD_LOCATION}))
  download_cpm()
else()
  file(READ ${CPM_DOWNLOAD_LOCATION} check)
  if("${check}" STREQUAL "")
    download_cpm()
  endif()
  unset(check)
endif()

include(${CPM_DOWNLOAD_LOCATION})

