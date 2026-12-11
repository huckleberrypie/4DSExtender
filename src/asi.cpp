// four_weights.asi
//
// Loaded by an ASI loader (Ultimate ASI Loader and the like), this DLL hooks
// the two LS3DF functions the extended skin needs and leaves everything else
// to the engine:
//
//   I3D_singlemesh::LoadImage        (LS3DF 1.2: 0x10056860)
//       after the retail skin block is read, the "4EXT" influences the addon
//       appended to the .4ds file are attached to the lod's SMeshDef;
//
//   I3D_singlemesh::UpdateLodVertices (LS3DF 1.2: 0x10054f60)
//       after the engine skinned the lod with its own two weights, the
//       vertices that carry extra influences are computed again from all of
//       them (skin.cpp).
//
// Both are detoured rather than replaced: the engine's own code still runs,
// so a model without an extended block is skinned exactly as before.
//
// Addresses are from mafia-re's annotations for patch 1.2 (ENGINE_VERSION
// 395) and are relative to LS3DF.dll's preferred base 0x10000000, which the
// engine does not relocate. The mod asks LS3DF for its engine version and
// refuses to hook anything else.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

#include "log.h"
#include "detour.h"
#include "ext4.h"
#include "skin.h"
#include "shadow.h"
#include "layout.h"

using namespace m4w;

namespace {

// LS3DF 1.2, from mafia-re's // FUNCTION: annotations.
const DWORD kUpdateLodVerticesRva = 0x10054f60 - 0x10000000;
const DWORD kSinglemeshLoadImageRva = 0x10056860 - 0x10000000;
// I3D_shadow::Prepare (I3d_shadow.cpp): vertices, light and texture of every
// shadow of the scene, before the visuals are queued.
const DWORD kShadowPrepareRva = 0x10052a90 - 0x10000000;
// The loader sets this to the file it is reading; I3d_singlemesh::LoadImage
// runs inside that read (mafia-re: load4ds.cpp).
const DWORD kImageFileNameRva = 0x101c3c04 - 0x10000000;

const int kEngineVersion12 = 395;

typedef void (__thiscall *UpdateLodVerticesFn)(void *self, int lod_index);
typedef void (__thiscall *LoadImageFn)(void *self);
typedef void (__thiscall *ShadowPrepareFn)(void *self);

UpdateLodVerticesFn g_original_update = NULL;
LoadImageFn g_original_load = NULL;
ShadowPrepareFn g_original_prepare = NULL;
bool g_installed = false;

volatile LONG g_in_handler = 0;

// The per-call guard is MSVC's SEH. Other compilers build without it; the
// vectored handler still reports what happened.
#if defined(_MSC_VER)
#define M4W_GUARD_BEGIN __try {
#define M4W_GUARD_END } __except (GuardFilter(GetExceptionInformation())) {}
#else
#define M4W_GUARD_BEGIN {
#define M4W_GUARD_END }
#endif

#if defined(_MSC_VER)
LONG CALLBACK GuardFilter(EXCEPTION_POINTERS *info) {
    if (info && info->ExceptionRecord) {
        Logf("guarded exception %08lX at %p", info->ExceptionRecord->ExceptionCode,
             info->ExceptionRecord->ExceptionAddress);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

void __declspec(noinline) __fastcall HookUpdateLodVertices(void *self,
                                                           void * /*edx*/,
                                                           int lod_index) {
    if (g_original_update)
        g_original_update(self, lod_index);

    M4W_GUARD_BEGIN
        SkinAfterUpdate(self, lod_index);
    M4W_GUARD_END
}

void __declspec(noinline) __fastcall HookLoadImage(void *self, void * /*edx*/) {
    if (g_original_load)
        g_original_load(self);

    M4W_GUARD_BEGIN
        SkinAttach(self);
    M4W_GUARD_END
}

// After the engine's own vertices, light and mask, the shadow's mask is drawn
// again from the caster's real geometry (shadow.cpp).
void __declspec(noinline) __fastcall HookShadowPrepare(void *self, void * /*edx*/) {
    if (g_original_prepare)
        g_original_prepare(self);

    M4W_GUARD_BEGIN
        ShadowAfterPrepare(self);
    M4W_GUARD_END
}

bool is_code(void *address) {
    MEMORY_BASIC_INFORMATION info;
    if (VirtualQuery(address, &info, sizeof(info)) == 0)
        return false;
    if (info.State != MEM_COMMIT)
        return false;
    DWORD protection = info.Protect & 0xff;
    if (protection != PAGE_EXECUTE && protection != PAGE_EXECUTE_READ &&
        protection != PAGE_EXECUTE_READWRITE &&
        protection != PAGE_EXECUTE_WRITECOPY)
        return false;
    unsigned char first = *(const unsigned char *)address;
    return first != 0x00 && first != 0xCC;
}

void install() {
    HMODULE engine = GetModuleHandleA("LS3DF.dll");
    if (!engine) {
        Logf("install: LS3DF.dll is not loaded; nothing hooked");
        return;
    }

    int version = -1;
    typedef int (__cdecl *GetEngineVersionFn)();
    GetEngineVersionFn get_version =
        (GetEngineVersionFn)GetProcAddress(engine, "GetEngineVersion");
    if (get_version)
        version = get_version();
    Logf("install: LS3DF.dll at %p, engine version %d", (void *)engine, version);
    if (version != kEngineVersion12) {
        Logf("install: this mod targets patch 1.2 (engine version %d); "
             "refusing to hook version %d", kEngineVersion12, version);
        return;
    }

    BYTE *base = (BYTE *)engine;
    void *update = base + kUpdateLodVerticesRva;
    void *load = base + kSinglemeshLoadImageRva;
    const char **image_file_name = (const char **)(base + kImageFileNameRva);

    if (!is_code(update) || !is_code(load)) {
        Logf("install: unexpected code at %p / %p; refusing to hook", update, load);
        return;
    }
    Logf("install: UpdateLodVertices=%p LoadImage=%p ImageFileName=%p", update,
         load, (void *)image_file_name);

    SkinInstall(image_file_name);

    if (ShadowEnabled()) {
        void *prepare = base + kShadowPrepareRva;
        IDirect3DDevice8 **device =
            (IDirect3DDevice8 **)(base + layout::IGRAPH_DEVICE_RVA);
        if (!is_code(prepare)) {
            Logf("install: unexpected code at %p; not hooking the shadows",
                 prepare);
        } else {
            ShadowSetDevice(device);
            ShadowSetCamera((void **)(base + layout::CURRENT_CAMERA_RVA));
            if (InstallDetour(prepare, (void *)&HookShadowPrepare,
                              (void **)&g_original_prepare)) {
                Logf("install: shadows hooked at %p (device slot %p)", prepare,
                     (void *)device);
            } else {
                Logf("install: could not hook I3D_shadow::Prepare");
            }
        }
    } else {
        Logf("install: shadow maps are off; the engine's own shadows stay");
    }

    if (!InstallDetour(update, (void *)&HookUpdateLodVertices,
                       (void **)&g_original_update)) {
        Logf("install: could not hook UpdateLodVertices");
        return;
    }
    if (!InstallDetour(load, (void *)&HookLoadImage, (void **)&g_original_load)) {
        Logf("install: could not hook I3D_singlemesh::LoadImage");
        RemoveDetour(update);
        return;
    }
    g_installed = true;
    Logf("install: ready");
}

DWORD WINAPI InstallThread(LPVOID) {
    // The engine may load after the ASI loader has already run.
    for (int i = 0; i < 900; ++i) {
        if (GetModuleHandleA("LS3DF.dll"))
            break;
        Sleep(100);
    }
    install();
    return 0;
}

// The module an address belongs to, and the offset in it: "LS3DF.dll+5AC2E".
// An address alone says nothing in a game that keeps its DLLs at a fixed base,
// so a fault can be named from mafia-re's annotations with this text.
void describe_address(void *address, char *out, int size) {
    out[0] = '\0';
    if (!address || size < 8)
        return;
    HMODULE module = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)address, &module) || !module)
        return;
    char path[MAX_PATH];
    path[0] = '\0';
    if (!GetModuleFileNameA(module, path, sizeof(path)))
        return;
    const char *name = strrchr(path, '\\');
    name = name ? name + 1 : path;
    _snprintf(out, size, "%s+%lX", name,
              (unsigned long)((const char *)address - (const char *)module));
    out[size - 1] = '\0';
}

LONG CALLBACK VectoredHandler(PEXCEPTION_POINTERS info) {
    if (InterlockedExchange(&g_in_handler, 1) != 0)
        return EXCEPTION_CONTINUE_SEARCH;

    if (info && info->ExceptionRecord) {
        EXCEPTION_RECORD *record = info->ExceptionRecord;
        // 0xE06D7363 is a C++ exception (the "msc" marker), and 0x40010006 is
        // OutputDebugString. Both are normal control flow: the engine throws and
        // catches them, and logging them filled 36 lines at start-up alone.
        if (record->ExceptionCode == 0xE06D7363 ||
            record->ExceptionCode == 0x40010006) {
            InterlockedExchange(&g_in_handler, 0);
            return EXCEPTION_CONTINUE_SEARCH;
        }
        char where[160];
        describe_address(record->ExceptionAddress, where, sizeof(where));
        Logf("exception %08lX at %p (%s; flags %08lX)",
             record->ExceptionCode, record->ExceptionAddress, where,
             record->ExceptionFlags);
        if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
            record->NumberParameters >= 2) {
            Logf("  access violation: %s address %p",
                 record->ExceptionInformation[0] ? "write to" : "read from",
                 (void *)record->ExceptionInformation[1]);
        }
        if (info->ContextRecord) {
            Logf("  eip=%p esp=%p ebp=%p eax=%p ebx=%p ecx=%p edx=%p",
                 (void *)info->ContextRecord->Eip,
                 (void *)info->ContextRecord->Esp,
                 (void *)info->ContextRecord->Ebp,
                 (void *)info->ContextRecord->Eax,
                 (void *)info->ContextRecord->Ebx,
                 (void *)info->ContextRecord->Ecx,
                 (void *)info->ContextRecord->Edx);
        }
    }

    InterlockedExchange(&g_in_handler, 0);
    return EXCEPTION_CONTINUE_SEARCH;
}

LONG WINAPI CrashFilter(EXCEPTION_POINTERS *info) {
    if (info && info->ExceptionRecord) {
        Logf("unhandled exception %08lX at %p",
             info->ExceptionRecord->ExceptionCode,
             info->ExceptionRecord->ExceptionAddress);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

typedef PVOID (WINAPI *AddVectoredExceptionHandlerFn)(ULONG, PVECTORED_EXCEPTION_HANDLER);

void install_handlers() {
    HMODULE kernel = GetModuleHandleA("kernel32.dll");
    AddVectoredExceptionHandlerFn add = kernel
        ? (AddVectoredExceptionHandlerFn)GetProcAddress(kernel, "AddVectoredExceptionHandler")
        : NULL;
    if (add)
        add(1, VectoredHandler);
    else
        Logf("handlers: AddVectoredExceptionHandler is not available");

    SetUnhandledExceptionFilter(CrashFilter);
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        LogInit(module);
        Logf("loaded");
        ShadowInit(module);
        install_handlers();

        HANDLE thread = CreateThread(NULL, 0, InstallThread, module, 0, NULL);
        if (thread)
            CloseHandle(thread);
        else
            Logf("could not start the install thread (%lu)", GetLastError());
    } else if (reason == DLL_PROCESS_DETACH) {
        if (g_installed) {
            RemoveAllDetours();
            g_installed = false;
        }
        SkinShutdown();
        ExtShutdown();
        ShadowShutdown();
        Logf("unloaded");
        LogShutdown();
    }
    return TRUE;
}
