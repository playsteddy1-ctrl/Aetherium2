#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace aetherium::mc {

enum class ModuleCategory {
    Combat,
    Movement,
    Visual,
    Hud,
    Player,
    Misc,
};

// Base class for Aetherium's Minecraft Bedrock modules. Modules are owned by
// ModuleManager and receive lifecycle callbacks on the render thread. Future
// modules (culling, ESP, HUD widgets, ...) only need to derive from this class
// and register themselves; no fake/placeholder modules are registered here.
class Module {
public:
    Module(std::string name, std::string description, ModuleCategory category);
    virtual ~Module() = default;

    Module(const Module&) = delete;
    Module& operator=(const Module&) = delete;

    const std::string& GetName() const { return name_; }
    const std::string& GetDescription() const { return description_; }
    ModuleCategory GetCategory() const { return category_; }
    bool IsEnabled() const { return enabled_; }

    void SetEnabled(bool enabled);
    void Toggle();

    // Override to install/remove per-module hooks or reset state.
    virtual void OnEnable() {}
    virtual void OnDisable() {}
    // Called once per rendered frame while enabled, on the render thread.
    virtual void OnTick() {}
    // Called once per rendered frame while enabled, after ImGui::NewFrame().
    virtual void OnRender() {}

private:
    std::string name_;
    std::string description_;
    ModuleCategory category_;
    bool enabled_ = false;
};

// Process-wide module registry. Registration order is preserved so future
// ClickGUI tabs can list modules deterministically.
class ModuleManager {
public:
    static ModuleManager& Get();

    Module* Register(std::unique_ptr<Module> module);
    Module* Find(const char* name);
    const Module* Find(const char* name) const;

    void ForEach(const std::function<void(Module&)>& fn);
    void TickAll();
    void RenderAll();
    std::size_t Count() const { return modules_.size(); }

private:
    ModuleManager() = default;

    std::vector<std::unique_ptr<Module>> modules_;
};

} // namespace aetherium::mc
