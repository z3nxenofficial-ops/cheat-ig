#ifndef RR_CAPTURE_H
#define RR_CAPTURE_H
#include <windows.h>

typedef struct RR_CAPTURE_STATE {
    HWND window;
    int initialized, enabled;
    DWORD error;
    ULONGLONG retry_at;
} RR_CAPTURE_STATE;

/* Call on the thread that owns the top-level window. No capture hooks. */
static DWORD rr_capture_update(HWND window, RR_CAPTURE_STATE* state, int enabled) {
    ULONGLONG now = GetTickCount64();
    enabled = enabled != 0;
    if (state->initialized && state->window == window && state->enabled == enabled) {
        if (!state->error || now < state->retry_at) return state->error;
    }
    state->initialized = 1; state->window = window; state->enabled = enabled;
    SetLastError(ERROR_SUCCESS);
    if (SetWindowDisplayAffinity(window, enabled ? 0x00000011u : 0u)) state->error = 0;
    else { state->error = GetLastError(); if (!state->error) state->error = ERROR_GEN_FAILURE; }
    state->retry_at = now + 2000;
    return state->error;
}
#endif
