-- Inkling for KOReader: open the AI chat app from the Tools menu or a gesture.
--
-- KOReader grabs its input devices exclusively (EVIOCGRAB), so Inkling would
-- get no touches while KOReader is merely paused. Opening Inkling lets go of
-- them, runs it in the foreground (KOReader waits), then takes them back and
-- repaints.
local Device = require("device")
local Dispatcher = require("dispatcher")
local UIManager = require("ui/uimanager")
local WidgetContainer = require("ui/widget/container/widgetcontainer")
local logger = require("logger")
local _ = require("gettext")

local LAUNCHER = "/mnt/us/extensions/inkling/launch.sh"

local Inkling = WidgetContainer:extend{
    name = "inkling",
    is_doc_only = false,
}

local function run_inkling()
    local input = Device.input
    local paths = {}
    for path in pairs(input.opened_devices or {}) do
        table.insert(paths, path)
    end
    for _, path in ipairs(paths) do
        input:close(path)
    end
    logger.info("Inkling: released input", table.concat(paths, " "))

    os.execute(LAUNCHER .. " --fg")

    for _, path in ipairs(paths) do
        local ok, err = pcall(input.open, input, path)
        if not ok then logger.warn("Inkling: could not reopen", path, err) end
    end
    UIManager:setDirty("all", "full")
end

function Inkling:onDispatcherRegisterActions()
    Dispatcher:registerAction("inkling_open", { category = "none", event = "InklingOpen", title = _("Inkling: open AI chat"), general = true })
end

function Inkling:init()
    self:onDispatcherRegisterActions()
    self.ui.menu:registerToMainMenu(self)
end

function Inkling:onInklingOpen()
    UIManager:nextTick(run_inkling)
    return true
end

function Inkling:addToMainMenu(menu_items)
    menu_items.inkling = {
        text = _("Inkling AI chat"),
        sorting_hint = "tools",
        callback = function(menu)
            if menu and menu.closeMenu then menu:closeMenu() end
            -- paint the closed menu before Inkling saves the screen
            UIManager:forceRePaint()
            UIManager:nextTick(run_inkling)
        end,
    }
end

return Inkling
