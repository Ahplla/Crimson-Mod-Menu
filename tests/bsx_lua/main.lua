local sdk = require("lib.crimson_menu")
local effect = sdk.damage("dealt")
local errors, applied = 0, 0
local menu = sdk.new({
    title = "SDK Tests", section = "Test", apply_initial = false,
    schema = {
        { type = "checkbox", key = "Enabled", default = true },
        { type = "slider", key = "Multiplier", default = 2, min = 0, max = 20 },
        { type = "input_text", key = "Name", default = "original" },
    },
    apply = function(values)
        applied = applied + 1
        return effect:apply(values.Enabled, values.Multiplier)
    end,
    on_error = function() errors = errors + 1 end,
})
menu:own(function() effect:close() end)
assert(menu:get("Multiplier") == 2, "out-of-range INI value must use the default")
assert(not menu:set("Multiplier", 0/0), "NaN must be rejected")
assert(not menu:set("Multiplier", 21), "out-of-range values must be rejected")
assert(not menu:set("Enabled", 1), "boolean settings must remain typed")
assert(not menu:set("Name", string.rep("x", 192)), "oversized bridge values must be rejected")
assert(applied == 0, "invalid values must not call gameplay")
assert(not pcall(sdk.new, { title = "Duplicate", schema = {
    { type = "checkbox", key = "same", default = false },
    { type = "checkbox", key = "same", default = true },
} }), "duplicate setting IDs must fail")

bsx.on("world_ready", function()
    local before = #game.hooks.list("on_damage")
    assert(menu:apply())
    assert(#game.hooks.list("on_damage") == before + 1)
    assert(menu:set("Multiplier", 3))
    local hooks = game.hooks.list("on_damage")
    assert(#hooks == before + 1 and hooks[#hooks].mult == 3, "updates must reuse one hook")
    assert(menu:set("Enabled", false))
    hooks = game.hooks.list("on_damage")
    assert(not hooks[#hooks].enabled, "disable must pause the participant")
    assert(menu:reset())
    assert(menu:get("Multiplier") == 2 and menu:get("Enabled"))
    assert(menu:set("Name", "persisted"))
    assert(menu:save(), "save must report persistence success")
    assert(bsx.config.string("Test", "Name", "") == "persisted")
    menu:close()
    menu:close()
    assert(#game.hooks.list("on_damage") == before, "cleanup must remove the owned participant")
    assert(not menu:set("Enabled", true))
    assert(not menu:save())
    assert(not effect:apply(true, 2))
    assert(errors == 0)
    local failing = sdk.new({ title = "Failure", schema = {}, apply = function() error("simulated failure") end })
    assert(failing.last_error and failing.last_error:find("simulated failure"))
    failing:close()
    bsx.log("PASS: Lua SDK configuration, validation, hooks, persistence, errors and cleanup")
end)
function on_unload() menu:close() end
