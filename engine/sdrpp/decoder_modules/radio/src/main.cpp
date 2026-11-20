#include "radio_module.h"

SDRPP_MOD_INFO{
    /* Name:            */ "radio",
    /* Description:     */ "Analog radio decoder",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 2, 0, 0,
    /* Max instances    */ 4  // ZeeSDR (Phase 3c): at most 4 receivers (zeesdr::Engine::kMaxReceivers); also caps config.json
};

MOD_EXPORT void _INIT_() {
    json def = json({});
    config.setPath(core::args["root"].s() + "/radio_config.json");
    config.load(def);
    // ZeeSDR: a hand-edited config may not be an object; each instance repairs its own entry (RadioModule)
    if (!config.conf.is_object()) { config.conf = json::object(); }
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new RadioModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (RadioModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}