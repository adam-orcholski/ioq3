if(NOT BUILD_CLIENT OR NOT BUILD_RENDERER_UNREAL)
    return()
endif()

if(NOT USE_RENDERER_DLOPEN)
    message(FATAL_ERROR "BUILD_RENDERER_UNREAL requires USE_RENDERER_DLOPEN")
endif()

include(utils/set_output_dirs)
include(renderer_common)

set(RENDERER_UNREAL_SOURCES
    ${SOURCE_DIR}/renderer_unreal/tr_ue.c
    ${SOURCE_DIR}/renderer_unreal/ue_mesh.c
    ${SOURCE_DIR}/renderer_unreal/ue_proto.c
    ${SOURCE_DIR}/renderercommon/tr_image_jpg.c
    ${SOURCE_DIR}/renderercommon/tr_image_png.c
    ${SOURCE_DIR}/renderercommon/tr_image_tga.c
    ${SOURCE_DIR}/renderercommon/puff.c
    ${RENDERER_LIBRARY_SOURCES}
)

set(RENDERER_UNREAL_BINARY renderer_unreal)

set(RENDERER_UNREAL_BINARY_SOURCES
    ${RENDERER_UNREAL_SOURCES}
    ${DYNAMIC_RENDERER_SOURCES})

add_library(${RENDERER_UNREAL_BINARY} SHARED ${RENDERER_UNREAL_BINARY_SOURCES})

target_link_libraries(      ${RENDERER_UNREAL_BINARY} PRIVATE ${RENDERER_LIBRARIES})
if(WIN32)
    target_link_libraries(${RENDERER_UNREAL_BINARY} PRIVATE advapi32)
endif()
target_include_directories( ${RENDERER_UNREAL_BINARY} PRIVATE ${RENDERER_INCLUDE_DIRS})
target_compile_definitions( ${RENDERER_UNREAL_BINARY} PRIVATE ${RENDERER_DEFINITIONS})
target_compile_options(     ${RENDERER_UNREAL_BINARY} PRIVATE ${RENDERER_COMPILE_OPTIONS})
target_link_options(        ${RENDERER_UNREAL_BINARY} PRIVATE ${RENDERER_LINK_OPTIONS})

set_output_dirs(${RENDERER_UNREAL_BINARY})
