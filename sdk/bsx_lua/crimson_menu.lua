-- 将普通 BSX MCM、设置校验与资源清理封装为可复用模块。
-- Wrap standard BSX MCM, settings validation and resource cleanup in a reusable module.
local sdk = {}

local function finite(v)
    return type(v) == "number" and v == v and v > -math.huge and v < math.huge
end

local function copy(t)
    local out = {}
    for k, v in pairs(t) do out[k] = v end
    return out
end

local function valid(spec, value)
    if spec.type == "checkbox" then return type(value) == "boolean" end
    if spec.type == "slider" then
        return finite(value) and value >= spec.min and value <= spec.max
    end
    if spec.type == "combo" or spec.type == "listbox" then
        return finite(value) and value == math.floor(value) and value >= 1 and value <= #spec.items
    end
    if spec.type == "color" then
        return type(value) == "string" and value:match("^#%x%x%x%x%x%x%x%x$") ~= nil
    end
    local limit = spec.type == "hotkey" and 64 or 128
    return type(value) == "string" and #value < limit and not value:find("%z")
end

function sdk.new(options)
    assert(type(options) == "table", "menu options must be a table")
    assert(type(options.title) == "string" and #options.title > 0 and #options.title < 64, "invalid menu title")
    assert(type(options.schema) == "table" and #options.schema <= 100, "invalid menu schema")
    local menu = { last_error = nil }
    local specs, values, schema, resources = {}, {}, {}, {}
    local controller, closed, updating = nil, false, false

    local function report(reason)
        menu.last_error = tostring(reason or "operation refused")
        bsx.log(options.title .. ": " .. menu.last_error)
        if options.on_error then pcall(options.on_error, menu.last_error) end
        return nil, menu.last_error
    end

    function menu:apply()
        if closed then return nil, "menu is closed" end
        if not options.apply then self.last_error = nil; return true end
        -- 应用函数接收副本，避免外部代码破坏已验证的设置状态。
        -- Give the apply function a copy so callers cannot corrupt validated settings.
        local ok, result, reason = pcall(options.apply, copy(values))
        if not ok then return report(result) end
        if not result then return report(reason) end
        self.last_error = nil
        return true
    end

    for _, source in ipairs(options.schema) do
        assert(type(source) == "table", "schema entries must be tables")
        local spec = copy(source)
        local decorative = spec.type == "section" or spec.type == "separator" or spec.type == "text" or spec.type == "button"
        if not decorative then
            assert(spec.type == "checkbox" or spec.type == "slider" or spec.type == "combo" or
                spec.type == "listbox" or spec.type == "input_text" or spec.type == "hotkey" or spec.type == "color", "unsupported control")
            assert(type(spec.key) == "string" and #spec.key > 0 and #spec.key < 64 and not specs[spec.key], "invalid or duplicate key")
            assert(spec.on_change == nil, "use the menu apply callback for state changes")
            if spec.type == "slider" then
                assert(finite(spec.min) and finite(spec.max) and spec.min <= spec.max, "invalid slider range")
            elseif spec.type == "combo" or spec.type == "listbox" then
                assert(type(spec.items) == "table" and #spec.items > 0, "options must be nonempty")
            end
            assert(valid(spec, spec.default), "invalid default for " .. spec.key)
            specs[spec.key] = spec
            spec.on_change = function(value, extra)
                if closed or updating then return end
                if spec.type == "color" then value = extra end
                if not valid(spec, value) then
                    updating = true
                    controller.set(spec.key, values[spec.key])
                    updating = false
                    report("invalid value for " .. spec.key)
                    return
                end
                values[spec.key] = value
                menu:apply()
            end
        elseif spec.type == "button" and spec.on_click then
            local action = spec.on_click
            spec.on_click = function()
                if closed then return end
                local ok, reason = pcall(action)
                if not ok then report(reason) end
            end
        end
        schema[#schema + 1] = spec
    end
    controller = bsx.ui.mcm({ title = options.title, section = options.section or "Main" }, schema)
    menu.panel = controller.panel
    updating = true
    for key, spec in pairs(specs) do
        local value = controller.get(key)
        if not valid(spec, value) then value = spec.default; controller.set(key, value) end
        values[key] = value
    end
    updating = false

    function menu:get(key) return values[key] end
    function menu:set(key, value)
        if closed then return nil, "menu is closed" end
        if not specs[key] or not valid(specs[key], value) then return nil, "invalid setting value" end
        local ok, reason = pcall(controller.set, key, value)
        if not ok then return report(reason) end
        if self.last_error then return nil, self.last_error end
        return true
    end
    function menu:reset()
        if closed then return nil, "menu is closed" end
        controller.reset()
        return self.last_error == nil, self.last_error
    end
    function menu:save()
        if closed then return nil, "menu is closed" end
        local ok, result, reason = pcall(controller.save)
        if not ok then return report(result) end
        if not result then return report(reason) end
        return true
    end
    function menu:own(cleanup)
        assert(type(cleanup) == "function", "cleanup must be a function")
        assert(not closed, "menu is closed")
        resources[#resources + 1] = cleanup
    end
    function menu:close()
        if closed then return end
        closed = true
        for i = #resources, 1, -1 do
            local ok, reason = pcall(resources[i])
            if not ok then report(reason) end
        end
        resources = {}
        controller.panel:remove()
    end
    if options.apply_initial ~= false then menu:apply() end
    return menu
end

-- 伤害句柄由 BSX 持有，底层游戏钩子仍由官方 CDAL 运行库实现。
-- BSX owns the damage handle and the official CDAL runtime implements its underlying game hook.
function sdk.damage(target)
    assert(target == "dealt" or target == "taken", "invalid damage target")
    local hook, closed = nil, false
    local effect = {}
    function effect:apply(enabled, multiplier)
        if closed then return nil, "damage effect is closed" end
        local limit = target == "dealt" and 20 or 5
        if type(enabled) ~= "boolean" or not finite(multiplier) or multiplier < 0 or multiplier > limit then
            return nil, "invalid damage multiplier"
        end
        if not hook and not enabled then return true end
        if not game.hooks or not game.hooks.add then return nil, "BSX gameplay hooks are unavailable" end
        if hook then return hook:set({ enabled = enabled, mult = multiplier }) end
        local reason
        hook, reason = game.hooks.add("on_damage", { target = target, mult = multiplier, enabled = enabled })
        if not hook then return nil, reason end
        return true
    end
    function effect:close()
        if closed then return end
        closed = true
        if hook then hook:remove(); hook = nil end
    end
    return effect
end

return sdk
