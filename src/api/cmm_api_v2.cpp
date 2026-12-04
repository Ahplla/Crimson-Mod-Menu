// API v2 预留占位文件（当前保持空实现，不注册也不分发 v2 函数表）。
// Reserved placeholder for a future API v2 adapter (intentionally empty; no v2 table is registered or dispatched).
//
// 设计原则与兼容性约束：
// Design principles and compatibility policy:
// 1. 常规新增功能必须继续追加在 CrimsonModMenuApiV1 表尾，保持既有成员偏移、ABI 版本 1 与 struct_size / CRIMSON_API_HAS 能力检查规则不变。
// 1. Ordinary feature additions must continue appending to the tail of CrimsonModMenuApiV1, preserving existing offsets, API version 1, and struct_size / CRIMSON_API_HAS capability checks.
// 2. 只有当未来出现确实无法在 v1 同表前缀兼容模型内表达的破坏性结构变更时，才启用本文件实现 API v2，并通过 CrimsonModMenu_GetApi 与 v1 并存协商。
// 2. Activate this file for API v2 only if a future unavoidable breaking layout change cannot be expressed within the v1 prefix-compatible table, serving v2 alongside v1 through CrimsonModMenu_GetApi version negotiation.
// 3. 即使未来启用 API v2，CrimsonModMenuApiV1 仍将继续保留，确保此前编译的所有旧模组无需重新编译即可正常运行。
// 3. Even if API v2 is activated in the future, CrimsonModMenuApiV1 will remain supported so all previously compiled mods continue running without recompilation.
