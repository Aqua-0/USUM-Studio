if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  cmake_minimum_required(VERSION 3.20)
  project(SequencePreview LANGUAGES NONE)
endif()

add_custom_target(sequence-preview
  COMMAND bash build.sh "${CMAKE_CURRENT_BINARY_DIR}"
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/SequencePreview.3gx"
  VERBATIM)
