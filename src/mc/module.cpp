#include "mc/module.h"

#include <algorithm>
#include <utility>

namespace aetherium::mc {

Module::Module(std::string name, std::string description, ModuleCategory category)
    : name_(std::move(name)), description_(std::move(description)), category_(category) {}

void Module::SetEnabled(bool enabled) {
    if (enabled_ == enabled) {
        return;
    }
    enabled_ = enabled;
    if (enabled_) {
        OnEnable();
    } else {
        OnDisable();
    }
}

void Module::Toggle() {
    SetEnabled(!enabled_);
}

ModuleManager& ModuleManager::Get() {
    static ModuleManager instance;
    return instance;
}

Module* ModuleManager::Register(std::unique_ptr<Module> module) {
    if (!module) {
        return nullptr;
    }
    if (Find(module->GetName().c_str()) != nullptr) {
        return nullptr;
    }
    Module* raw = module.get();
    modules_.push_back(std::move(module));
    return raw;
}

Module* ModuleManager::Find(const char* name) {
    if (name == nullptr) {
        return nullptr;
    }
    for (auto& module : modules_) {
        if (module && module->GetName() == name) {
            return module.get();
        }
    }
    return nullptr;
}

const Module* ModuleManager::Find(const char* name) const {
    if (name == nullptr) {
        return nullptr;
    }
    for (const auto& module : modules_) {
        if (module && module->GetName() == name) {
            return module.get();
        }
    }
    return nullptr;
}

void ModuleManager::ForEach(const std::function<void(Module&)>& fn) {
    if (!fn) {
        return;
    }
    for (auto& module : modules_) {
        if (module) {
            fn(*module);
        }
    }
}

void ModuleManager::TickAll() {
    for (auto& module : modules_) {
        if (module && module->IsEnabled()) {
            module->OnTick();
        }
    }
}

void ModuleManager::RenderAll() {
    for (auto& module : modules_) {
        if (module && module->IsEnabled()) {
            module->OnRender();
        }
    }
}

} // namespace aetherium::mc
