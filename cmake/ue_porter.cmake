if(NOT BUILD_CLIENT OR NOT BUILD_RENDERER_UNREAL)
    return()
endif()

include(utils/set_output_dirs)

add_executable(ue_porter
    ${SOURCE_DIR}/renderer_unreal/ue_porter.c
    ${SOURCE_DIR}/renderer_unreal/ue_mesh.c
    ${SOURCE_DIR}/renderer_unreal/ue_proto.c
    ${SOURCE_DIR}/renderercommon/puff.c
    ${SOURCE_DIR}/qcommon/q_shared.c
    ${SOURCE_DIR}/qcommon/q_math.c)

target_include_directories(ue_porter PRIVATE ${RENDERER_INCLUDE_DIRS})
target_compile_definitions(ue_porter PRIVATE ${RENDERER_DEFINITIONS})
target_link_libraries(ue_porter PRIVATE ${RENDERER_LIBRARIES})

set_output_dirs(ue_porter)
