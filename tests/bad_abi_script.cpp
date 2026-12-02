#include "irige/script_api.h"

extern "C" IRIGE_SCRIPT_EXPORT const IrigeScriptVTable* irige_script_entry(void) {
    static const IrigeScriptVTable vtable{
        999u,
        "bad_abi_fixture",
        nullptr,
        nullptr,
        nullptr,
    };
    return &vtable;
}
