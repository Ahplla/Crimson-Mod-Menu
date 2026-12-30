# 文件用途：INI 桥接模块构建脚本（全部编入宿主 CrimsonModMenu.asi）
# File purpose: build script of the INI bridge module (all sources compile into the host CrimsonModMenu.asi)

# 全部桥接代码编入同一个 ASI，对外只使用统一注册 API。
# All bridge code compiles into the same ASI and uses only the unified registration API externally.
set(CMM_INI_BRIDGE_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/ini_document.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/json_mini.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/inimeta.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/ini_analysis.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/heuristics.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/bridge.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/orphan_detector.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime.cpp)
target_sources(CrimsonModMenu PRIVATE ${CMM_INI_BRIDGE_SOURCES})
set(CMM_INI_BRIDGE_SOURCES "${CMM_INI_BRIDGE_SOURCES}" PARENT_SCOPE)
