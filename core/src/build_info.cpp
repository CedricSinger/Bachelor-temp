#include "sr/build_info.hpp"

#include "build_config.hpp"   // von CMake im Build-Ordner erzeugt

namespace sr::build {

    const char* version()      { return SR_CFG_PROJECT_VERSION; }
    const char* build_type()   { return SR_CFG_BUILD_TYPE; }
    const char* compiler()     { return SR_CFG_COMPILER; }
    const char* flags()        { return SR_CFG_FLAGS; }
    const char* git_revision() { return SR_CFG_GIT_REV; }

    // __OPTIMIZE__ ab -O1
    bool optimized() {
#ifdef __OPTIMIZE__
        return true;
#else
        return false;
#endif
    }

    bool asserts_enabled() {
#ifdef NDEBUG
        return false;
#else
        return true;
#endif
    }

    // Alles in einer Zeile
    std::string summary() {
        std::string s = "sequenced_routes ";
        s += version();
        s += " | ";
        s += build_type();
        s += " | ";
        s += compiler();
        s += " | ";
        s += flags();
        s += optimized() ? " | optimized" : " | NOT OPTIMIZED";
        if (asserts_enabled()) s += " | asserts on";
        s += " | git ";
        s += git_revision();
        return s;
    }

}  // namespace sr::build
