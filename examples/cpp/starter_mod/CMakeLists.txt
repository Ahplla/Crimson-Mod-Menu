# 文件用途：极简 C++ 示例模组（starter_mod.asi）的构建配置
# File purpose: build configuration for the minimal C++ starter mod (starter_mod.asi)
add_library(starter_mod SHARED
    starter_mod.cpp
)

# 只需公开头文件目录（单头文件 C++ SDK）
# Only the public include directory (header-only C++ SDK) is needed
target_include_directories(starter_mod PRIVATE
    ${CMAKE_SOURCE_DIR}/include
)

# 输出文件名为 starter_mod.asi
# Output file name starter_mod.asi
set_target_properties(starter_mod PROPERTIES
    PREFIX ""
    SUFFIX ".asi"
    OUTPUT_NAME "starter_mod"
)
