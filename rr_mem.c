/* rr_mem.c - SmxRing section transport and target-module lookup.
 *
 * The payload driver owns a named section plus two events; this file maps that
 * section and exchanges one request at a time through it. There is no device
 * handle and no IOCTL. The channel layout below must stay byte-compatible with
 * src/driver/smx.h - a mismatch shows up as "driver not ready", never as a
 * partial success.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "rr_mem.h"
#include "rr_user_range.h"

/* ---------------------------------------------------------------- wire */

#define SMX_MAX_TRANSFER 0x10000
#define SMX_BATCH_MAX    64
#define SMX_CHANNEL_SIZE 0x11000
#define SMX_NAME_SALT    0x8F2A9C4BUL
#define SMX_RPC_TIMEOUT  2000

enum {
    SMX_OP_NONE = 0,
    SMX_OP_READ, SMX_OP_WRITE, SMX_OP_BASE, SMX_OP_PEB,
    SMX_OP_REGION, SMX_OP_BATCH, SMX_OP_HIDE, SMX_OP_ALLOC, SMX_OP_CONTEXT
};

#pragma pack(push, 1)
typedef struct { ULONGLONG address; ULONG size; ULONG offset; } SMX_BITEM;
typedef struct { ULONGLONG rip, rsp, rbp, rflags; ULONG tid, ok; } SMX_CTX;
typedef struct { ULONG_PTR base, size; ULONG state, protect, type, pad; } SMX_REGION;
typedef struct {
    volatile LONG state;
    volatile LONG op;
    LONG  status;
    ULONG pid;
    ULONG size;
    ULONG count;
    ULONG total;
    ULONG_PTR address;
    ULONG_PTR aux;
    ULONG_PTR result;
    SMX_BITEM items[SMX_BATCH_MAX];
    UCHAR data[SMX_MAX_TRANSFER];
    UCHAR flags[SMX_BATCH_MAX];
} SMX_CHANNEL;
#pragma pack(pop)

/* ---------------------------------------------------------------- channel */

static HANDLE       g_section = NULL;
static SMX_CHANNEL* g_chan    = NULL;
static HANDLE       g_req     = NULL;
static HANDLE       g_rep     = NULL;
static uint64_t     g_peb_cache = 0;
static CRITICAL_SECTION g_lock;
static int          g_lockReady = 0;

/* Small-read status belongs to the calling thread: roster scanning and frame
 * sampling run concurrently and must not overwrite one another's result. */
static __declspec(thread) int g_ok = 0;

uint32_t g_rr_pid = 0;

static volatile long g_calls = 0;
static volatile long g_bytes = 0;

long rr_stat_calls(void) { return g_calls; }
long rr_stat_bytes(void) { return g_bytes; }
void rr_stat_reset(void) { g_calls = 0; g_bytes = 0; }

/* Same arithmetic as SmxToken() in src/driver/smx.h. */
static ULONG channel_token(ULONG boot_id) {
    ULONG key = boot_id ^ SMX_NAME_SALT;
    key ^= key << 13;
    key ^= key >> 17;
    key ^= key << 5;
    return key ? key : 0xA5A5A5A5UL;
}

static ULONG read_boot_id(void) {
    DWORD value = 0, size = sizeof(value);
    LONG status = RegGetValueW(HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management\\PrefetchParameters",
        L"BootId", RRF_RT_REG_DWORD, NULL, &value, &size);
    return status == ERROR_SUCCESS ? (ULONG)value : 0;
}

static void channel_names(ULONG token, wchar_t* section, wchar_t* request, wchar_t* reply) {
    swprintf(section, 64, L"Global\\%08X", token);
    swprintf(request, 64, L"Global\\%08X", token ^ 0x5A5A5A5AUL);
    swprintf(reply,   64, L"Global\\%08X", token ^ 0xA5A5A5A5UL);
}

int rr_drv_open(void) {
    if (g_chan && g_req && g_rep) return 1;

    const ULONG boot_id = read_boot_id();
    if (!boot_id) return 0;
    wchar_t section_name[64], request_name[64], reply_name[64];
    channel_names(channel_token(boot_id), section_name, request_name, reply_name);

    g_section = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, section_name);
    if (!g_section) return 0;

    g_chan = (SMX_CHANNEL*)MapViewOfFile(g_section, FILE_MAP_ALL_ACCESS, 0, 0,
                                         SMX_CHANNEL_SIZE);
    if (!g_chan) { rr_drv_close(); return 0; }

    g_req = OpenEventW(EVENT_ALL_ACCESS, FALSE, request_name);
    g_rep = OpenEventW(EVENT_ALL_ACCESS, FALSE, reply_name);
    if (!g_req || !g_rep) { rr_drv_close(); return 0; }

    if (!g_lockReady) {
        InitializeCriticalSection(&g_lock);
        g_lockReady = 1;
    }
    return 1;
}

void rr_drv_close(void) {
    if (g_chan) { UnmapViewOfFile(g_chan); g_chan = NULL; }
    if (g_section) { CloseHandle(g_section); g_section = NULL; }
    if (g_req) { CloseHandle(g_req); g_req = NULL; }
    if (g_rep) { CloseHandle(g_rep); g_rep = NULL; }
    g_peb_cache = 0;
    g_ok = 0;
}

int rr_drv_live(void) { return g_ok; }

int rr_drv_ready(void) { return (g_chan && g_req && g_rep) ? 1 : 0; }

/* One request at a time. The section is shared with the driver for the whole
 * boot, so the lock also keeps two client threads from sharing a reply slot. */
static int rpc_begin(void) {
    if (!g_chan || !g_req || !g_rep) return 0;
    EnterCriticalSection(&g_lock);
    g_chan->op = SMX_OP_NONE;
    g_chan->status = 0;
    g_chan->pid = g_rr_pid;
    g_chan->size = 0;
    g_chan->count = 0;
    g_chan->total = 0;
    g_chan->address = 0;
    g_chan->aux = 0;
    g_chan->result = 0;
    return 1;
}

static LONG rpc_call(ULONG op) {
    g_chan->op = (LONG)op;
    InterlockedExchange(&g_chan->state, 1);
    SetEvent(g_req);

    const DWORD wait = WaitForSingleObject(g_rep, SMX_RPC_TIMEOUT);
    LONG status = -1;
    if (wait == WAIT_OBJECT_0 && g_chan->state == 2)
        status = g_chan->status;

    InterlockedExchange(&g_chan->state, 0);
    g_calls++;
    return status;
}

static void rpc_end(void) { LeaveCriticalSection(&g_lock); }

/* Hide. */

int rr_drv_hide_process(uint32_t pid, int hide) {
    if (!pid || !rpc_begin()) return 0;
    g_chan->pid = pid;
    g_chan->aux = hide ? 1 : 0;
    const LONG status = rpc_call(SMX_OP_HIDE);
    rpc_end();
    return status >= 0;
}

/* Allocate in the target. */

int rr_drv_alloc_remote(uint32_t pid, size_t size, uint32_t protect, uint64_t* out) {
    if (out) *out = 0;
    if (!pid || !out || size == 0 || size > 0x2000000u || !rpc_begin()) return 0;
    g_chan->pid = pid;
    g_chan->address = (ULONG_PTR)protect;
    g_chan->size = (ULONG)size;
    const LONG status = rpc_call(SMX_OP_ALLOC);
    const ULONG_PTR result = g_chan->result;
    rpc_end();
    if (status < 0 || !result) return 0;
    *out = result;
    return 1;
}

/* Thread context (read). */

long rr_drv_get_context(uint32_t thread_id, RR_THREAD_CTX* out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!thread_id || !out || !rpc_begin()) return -1;
    g_chan->aux = thread_id;
    const LONG status = rpc_call(SMX_OP_CONTEXT);
    if (status >= 0) {
        SMX_CTX wire;
        memcpy(&wire, g_chan->data, sizeof(wire));
        out->rip = wire.rip;
        out->rsp = wire.rsp;
        out->rbp = wire.rbp;
        out->rflags = wire.rflags;
        out->tid = wire.tid;
        out->ok = wire.ok;
    }
    rpc_end();
    return status;
}

int rr_query_region(uint64_t addr, RR_REGION* out) {
    if (!out || !rr_user_range(addr, 1) || !rpc_begin()) return 0;
    g_chan->address = (ULONG_PTR)addr;
    const LONG status = rpc_call(SMX_OP_REGION);
    if (status >= 0) {
        SMX_REGION wire;
        memcpy(&wire, g_chan->data, sizeof(wire));
        out->base = wire.base;
        out->size = wire.size;
        out->state = wire.state;
        out->protect = wire.protect;
        out->type = wire.type;
    }
    rpc_end();
    return status >= 0;
}

/* Batch. */

long g_batch_status = 0, g_batch_info = 0, g_batch_expected = 0;

int rr_read_batch(RR_RD_REQ* items, int n) {
    if (!items || n <= 0 || n > SMX_BATCH_MAX) return 0;

    size_t total = 0;
    for (int i = 0; i < n; i++) {
        if (!items[i].dst || items[i].size > 0x10000u ||
            !rr_user_range(items[i].addr, items[i].size)) return -1;
        total += items[i].size;
    }
    if (total == 0) return 0;

    /* Split batches that exceed the driver reply budget. Each returned item
     * status must still be checked before its bytes are used. */
    if (total > 0xF000u) {
        int head = 0;
        size_t acc = 0;
        while (head < n && acc + items[head].size <= 0xF000u) acc += items[head].size, head++;
        if (head == 0) return 0;
        if (head == n) return 0;
        const int a = rr_read_batch(items, head);
        const int b = rr_read_batch(items + head, n - head);
        if (a < 0 && b < 0) return -1;
        return (a > 0 ? a : 0) + (b > 0 ? b : 0);
    }

    if (!rpc_begin()) return -1;
    g_chan->count = (ULONG)n;
    g_chan->total = (ULONG)total;
    ULONG offset = 0;
    for (int i = 0; i < n; i++) {
        g_chan->items[i].address = items[i].addr;
        g_chan->items[i].size = items[i].size;
        g_chan->items[i].offset = offset;
        offset += items[i].size;
    }

    const LONG status = rpc_call(SMX_OP_BATCH);
    if (status < 0) { rpc_end(); return -1; }

    int ok = 0;
    for (int i = 0; i < n; i++) {
        if (g_chan->flags[i]) {
            memcpy(items[i].dst, g_chan->data + g_chan->items[i].offset, items[i].size);
            ok++;
        }
    }
    g_bytes += (long)total;
    rpc_end();
    return ok > 0 ? ok : -1;
}

/* Read. */

int rr_read(uint64_t addr, void* out, size_t n) {
    g_ok = 0;
    if (!out || n > 0x10000u || !rr_user_range(addr, n) || !rpc_begin()) return 0;
    g_chan->address = (ULONG_PTR)addr;
    g_chan->size = (ULONG)n;
    const LONG status = rpc_call(SMX_OP_READ);
    if (status >= 0) {
        memcpy(out, g_chan->data, n);
        g_bytes += (long)n;
        g_ok = 1;
    }
    rpc_end();
    return status >= 0;
}

int rr_write(uint64_t addr, const void* in, size_t n) {
    if (!in || n > 0x10000u || !rr_user_range(addr, n) || !rpc_begin()) return 0;
    g_chan->address = (ULONG_PTR)addr;
    g_chan->size = (ULONG)n;
    memcpy(g_chan->data, in, n);
    const LONG status = rpc_call(SMX_OP_WRITE);
    if (status >= 0) g_bytes += (long)n;
    rpc_end();
    return status >= 0;
}

int rr_ok(void) { return g_ok; }

uint64_t rr_u64(uint64_t a) { uint64_t v = 0; g_ok = 0; rr_read(a, &v, 8); return v; }
uint32_t rr_u32(uint64_t a) { uint32_t v = 0; g_ok = 0; rr_read(a, &v, 4); return v; }
int32_t  rr_i32(uint64_t a) { int32_t  v = 0; g_ok = 0; rr_read(a, &v, 4); return v; }
float    rr_f32(uint64_t a) { float    v = 0; g_ok = 0; rr_read(a, &v, 4); return v; }

/* Process. */

typedef struct _RR_PE32 { DWORD dwSize, cntUsage, th32ProcessID; ULONG_PTR th32DefaultHeapID;
    DWORD th32ModuleID, cntThreads, th32ParentProcessID; LONG pcPriClassBase; DWORD dwFlags;
    CHAR szExeFile[MAX_PATH]; } RR_PE32;

int rr_process_visible(uint32_t pid) {
    if (!pid) return 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return -1;
    RR_PE32 e;
    e.dwSize = sizeof(e);
    typedef BOOL (WINAPI* F)(HANDLE, RR_PE32*);
    F first = (F)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Process32First");
    F next  = (F)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Process32Next");
    int found = 0;
    if (first && first(snap, &e)) {
        do {
            if (e.th32ProcessID == pid) { found = 1; break; }
        } while (next && next(snap, &e));
    }
    CloseHandle(snap);
    return found;
}

int rr_attach(const char* exe_name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    RR_PE32 e;
    e.dwSize = sizeof(e);
    typedef BOOL (WINAPI* F)(HANDLE, RR_PE32*);
    F first = (F)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Process32First");
    F next  = (F)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Process32Next");
    int found = 0;
    if (first && first(snap, &e)) {
        do {
            if (!_stricmp(e.szExeFile, exe_name)) {
                if (e.th32ProcessID != g_rr_pid) g_peb_cache = 0;
                g_rr_pid = e.th32ProcessID;
                found = 1;
                break;
            }
        } while (next && next(snap, &e));
    }
    CloseHandle(snap);
    return found;
}

static int rpc_ptr(ULONG op, uint64_t* out) {
    *out = 0;
    if (!rpc_begin()) return 0;
    const LONG status = rpc_call(op);
    const ULONG_PTR result = g_chan->result;
    rpc_end();
    if (status < 0 || !result) return 0;
    *out = result;
    return 1;
}

uint64_t rr_image_base(void) {
    uint64_t b = 0;
    return rpc_ptr(SMX_OP_BASE, &b) ? b : 0;
}

uint64_t rr_peb(void) {
    if (g_peb_cache) return g_peb_cache;
    if (rpc_ptr(SMX_OP_PEB, &g_peb_cache)) return g_peb_cache;
    return 0;
}

/* Windows x64 PEB/LDR offsets used by this reader. Verify on other builds:
 *   PEB +0x10: ImageBaseAddress; +0x18: Ldr
 *   LDR +0x10: InLoadOrderModuleList head
 *   Entry +0x00: Flink; +0x30: DllBase; +0x40: SizeOfImage
 *   Entry +0x58: BaseDllName (counted UNICODE_STRING).
 */
#define PL(v) ((v) >= 0x10000ULL && (v) < 0x00007FFFFFFFFFFFULL)

int rr_module(const char* name, uint64_t* base, uint32_t* size) {
    *base = 0;
    if (size) *size = 0;
    uint64_t peb = rr_peb();
    if (!peb) return 0;

    uint64_t ldr = rr_u64(peb + 0x18);
    if (!PL(ldr)) return 0;
    uint64_t head = ldr + 0x10;
    uint64_t cur  = rr_u64(head);
    if (!PL(cur)) return 0;

    wchar_t want[64];
    MultiByteToWideChar(CP_ACP, 0, name, -1, want, 64);
    size_t want_len = wcslen(want);

    for (int i = 0; i < 512; i++) {
        if (cur == head || !PL(cur)) break;

        /* BaseDllName is a UNICODE_STRING at entry+0x58 */
        USHORT blen = (USHORT)rr_u32(cur + 0x58);
        uint64_t bbuf = rr_u64(cur + 0x60);
        if (blen > 0 && blen < 512 && PL(bbuf)) {
            wchar_t got[256];
            size_t chars = blen / 2;
            if (chars > 255) chars = 255;
            if (rr_read(bbuf, got, chars * 2)) {
                got[chars] = 0;
                if (_wcsicmp(got, want) == 0) {
                    *base = rr_u64(cur + 0x30);
                    if (size) *size = rr_u32(cur + 0x40);
                    return PL(*base) ? 1 : 0;
                }
            }
        }
        cur = rr_u64(cur);
    }
    return 0;
}

/* Scan. */

int rr_modules(char* names, uint64_t* bases, uint32_t* sizes, int max) {
    if (!names || !bases || max <= 0) return 0;
    uint64_t peb = rr_peb();
    if (!peb) return 0;
    uint64_t ldr = rr_u64(peb + 0x18);
    if (!PL(ldr)) return 0;
    uint64_t head = ldr + 0x10;
    uint64_t cur = rr_u64(head);
    if (!PL(cur)) return 0;

    int n = 0;
    for (int i = 0; i < 512 && n < max; i++) {
        if (cur == head || !PL(cur)) break;
        USHORT blen = (USHORT)rr_u32(cur + 0x58);
        uint64_t bbuf = rr_u64(cur + 0x60);
        char* slot = names + (size_t)n * 64;
        slot[0] = 0;
        if (blen > 0 && blen < 512 && PL(bbuf)) {
            wchar_t got[256];
            size_t chars = blen / 2;
            if (chars > 255) chars = 255;
            if (rr_read(bbuf, got, chars * 2)) {
                got[chars] = 0;
                WideCharToMultiByte(CP_ACP, 0, got, -1, slot, 64, NULL, NULL);
            }
        }
        bases[n] = rr_u64(cur + 0x30);
        if (sizes) sizes[n] = rr_u32(cur + 0x40);
        if (slot[0]) n++;
        cur = rr_u64(cur);
    }
    return n;
}

int rr_scan(uint64_t start, uint64_t size, const uint8_t* pat, const char* mask,
            uint64_t* hits, int max_hits) {
    if (!size || !pat || !mask) return 0;
    size_t plen = strlen(mask);
    if (!plen || plen > 128 || size < plen) return 0;

    enum { CHUNK = 0x10000 };
    static uint8_t buf[CHUNK + 128];
    int found = 0;

    for (uint64_t off = 0; off + plen <= size; off += CHUNK) {
        size_t want = (size_t)((size - off) < CHUNK ? (size - off) : CHUNK);
        size_t read_n = want + plen - 1;
        if (read_n > sizeof(buf)) read_n = sizeof(buf);
        if (!rr_read(start + off, buf, read_n)) continue;

        for (size_t i = 0; i + plen <= read_n; i++) {
            size_t k = 0;
            for (; k < plen; k++) {
                if (mask[k] == 'x' && buf[i + k] != pat[k]) break;
            }
            if (k == plen) {
                if (found < max_hits) hits[found] = start + off + i;
                found++;
                if (found >= max_hits) return found;
            }
        }
    }
    return found;
}







