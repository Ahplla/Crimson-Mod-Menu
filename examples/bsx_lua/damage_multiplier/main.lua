-- 构建脚本将共享 SDK 放入示例的 lib 目录，BSX 按脚本目录加载模块。
-- The build stages the shared SDK in this example's lib directory for BSX module loading.
local sdk = require("lib.crimson_menu")
local effect = sdk.damage("dealt")
local menu
menu = sdk.new({
    title = "Damage Multiplier",
    section = "Damage",
    apply_initial = false,
    schema = {
        { type = "text", label = "Changes approval and ServerCommands=1 are required." },
        { type = "checkbox", key = "Enabled", label = "Enable damage multiplier", default = true },
        { type = "slider", key = "Multiplier", label = "Damage dealt", default = 2, min = 0, max = 20 },
        { type = "button", label = "Retry applying damage", on_click = function() menu:apply() end },
    },
    apply = function(values)
        local ok, reason = effect:apply(values.Enabled, values.Multiplier)
        if ok then bsx.log("Damage effect applied: enabled=" .. tostring(values.Enabled) .. ", multiplier=" .. values.Multiplier) end
        return ok, reason
    end,
    on_error = function(reason) bsx.ui.toast("Damage effect unavailable: " .. reason, { level = "warn" }) end,
})
menu:own(function() effect:close() end)
local ready = bsx.on("world_ready", function() menu:apply() end)
menu:own(function() ready:stop() end)
menu:apply()

-- 正常卸载显式释放；出错停止时 BSX 也会回收脚本拥有的句柄。
-- Release explicitly on ordinary unload; BSX also reclaims script-owned handles after an error stop.
function on_unload() menu:close() end
