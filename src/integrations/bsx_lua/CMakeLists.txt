include(${CMAKE_CURRENT_SOURCE_DIR}/dependencies.cmake)
# 全部 BSX 转换代码编入同一个 ASI，外部接口只使用统一注册表。
# Compile every BSX conversion component into the same ASI and use only the unified registration API.
target_sources(CrimsonModMenu PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/model.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/adapter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime.cpp)
target_include_directories(CrimsonModMenu PRIVATE ${CMM_BSX_DEPS}/bsx/include ${CMM_BSX_DEPS}/bsx/lua)
add_executable(cmm_bsx_tests tests.cpp model.cpp adapter.cpp)
target_include_directories(cmm_bsx_tests PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMM_BSX_DEPS}/bsx/include ${CMM_BSX_DEPS}/bsx/lua)
