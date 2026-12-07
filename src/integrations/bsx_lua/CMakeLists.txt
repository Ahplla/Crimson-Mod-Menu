include(${CMAKE_CURRENT_SOURCE_DIR}/dependencies.cmake)
# 可选配套 BSX 插件：通过 BSX.ExternalMenu.Host/1 向 BSX 注册外部菜单开关状态
# Optional companion BSX plugin: registers external menu open state via BSX.ExternalMenu.Host/1
add_library(cmm_bsx_bridge MODULE external_menu_plugin.cpp)
target_include_directories(cmm_bsx_bridge PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMM_BSX_DEPS}/bsx/include)
set_target_properties(cmm_bsx_bridge PROPERTIES
    OUTPUT_NAME "CrimsonModMenu.BsxBridge"
    PREFIX ""
    SUFFIX ".dll")
set(CMM_BSX_BRIDGE_PAYLOAD_HEADER "${CMAKE_SOURCE_DIR}/generated/cmm_bsx_bridge_payload.h")
add_custom_command(OUTPUT "${CMM_BSX_BRIDGE_PAYLOAD_HEADER}"
    COMMAND "${CMM_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_SOURCE_DIR}/scripts/embed-bsx-bridge.ps1"
        -InputPath "$<TARGET_FILE:cmm_bsx_bridge>"
        -OutputPath "${CMM_BSX_BRIDGE_PAYLOAD_HEADER}"
    DEPENDS cmm_bsx_bridge "${CMAKE_SOURCE_DIR}/scripts/embed-bsx-bridge.ps1" VERBATIM)
add_custom_target(cmm_bsx_bridge_payload DEPENDS "${CMM_BSX_BRIDGE_PAYLOAD_HEADER}")
# 全部 BSX 转换代码编入同一个 ASI，外部接口只使用统一注册表。
# Compile every BSX conversion component into the same ASI and use only the unified registration API.
target_sources(CrimsonModMenu PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/model.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/adapter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/bridge_installer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime.cpp)
add_dependencies(CrimsonModMenu cmm_bsx_bridge_payload)
target_include_directories(CrimsonModMenu PRIVATE ${CMM_BSX_DEPS}/bsx/include ${CMM_BSX_DEPS}/bsx/lua)
add_executable(cmm_bsx_tests tests.cpp model.cpp adapter.cpp bridge_installer.cpp)
add_dependencies(cmm_bsx_tests cmm_bsx_bridge cmm_bsx_bridge_payload)
target_include_directories(cmm_bsx_tests PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/generated ${CMM_BSX_DEPS}/bsx/include ${CMM_BSX_DEPS}/bsx/lua)
target_link_libraries(cmm_bsx_tests PRIVATE cmm_miniz)
