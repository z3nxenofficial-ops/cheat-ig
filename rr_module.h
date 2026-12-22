#ifndef RR_MODULE_H
#define RR_MODULE_H
#include <windows.h>
#include <wchar.h>
/* Configuration and resources belong to this standalone executable. */
static HMODULE rr_own_module(void) {
    HMODULE module=NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|
                      GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                      (LPCWSTR)(const void*)&rr_own_module,&module);
    return module;
}
static DWORD rr_config_base(wchar_t* path,DWORD capacity) {
    return GetModuleFileNameW(rr_own_module(),path,capacity);
}
#endif
