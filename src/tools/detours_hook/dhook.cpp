// dhook.cpp —— 用 Microsoft Detours 做进程内 API 拦截的最小可用样例
//
// 为什么需要 Detours:
//   自研 memtrack 走 IAT 改写, 只能拦住"通过 IAT 间接调用"的那些点。
//   如果 Qt 内部先用 GetProcAddress 拿到 VirtualAlloc 再直接调用, 或者直接调
//   ntdll!NtAllocateVirtualMemory, IAT hook 就拦不到。
//   Detours 改写函数入口 (trampoline), 任何调用方都绕不过去。
//
// 拦截点:
//   kernel32!VirtualAlloc / VirtualFree
//   ntdll!NtAllocateVirtualMemory / NtFreeVirtualMemory
//   ntdll!RtlAllocateHeap / RtlReAllocateHeap / RtlFreeHeap
//   (Rtl* 这组才是关键: CRT 的 malloc/free 是经 IAT 调 ntdll 的 RtlAllocateHeap,
//    而 ntdll 内部再调 NtAllocateVirtualMemory 是同模块内的直接调用, 拦不到。)
//
// 【本文件最重要的设计约束 —— hook 路径必须零分配】
//   第一版把记录写文件 + DbgHelp 符号化都放在 hook 里, 结果目标进程必崩:
//     * hook 里调 std::string / malloc -> 递归回 hook -> 栈溢出
//       (0xC0000409 STATUS_STACK_BUFFER_OVERRUN)
//     * hook 里调 malloc 会再次拿进程堆锁, 而此刻正持有它 -> 死锁
//   所以现在的结构是:
//     hook 路径 : 只做 CaptureStackBackTrace + 把裸地址写进预分配环形缓冲
//     刷新路径 : 独立线程, 周期性把缓冲里的地址用 DbgHelp 符号化后落盘
//
// 输出: JSON Lines, 每行一条分配记录:
//   {"op":"rtllalloc","size":67108864,"addr":"0x...","stack":["模块!函数", ...]}
//
// 构建: 见 build_detours.ps1 (先 nmake 编 detours.lib, 再用 cl 编本文件)
// 运行: 注入后自动安装 hook (DllMain 里起线程做 DetourTransaction)
//       memtrack_inject.exe <pid> dhook.dll

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>

#include <detours.h>

#include <cstdio>
#include <cstring>

namespace {

// ---------------------------------------------------------------------------
// 环形缓冲: 预分配, hook 路径只往里写
// ---------------------------------------------------------------------------
constexpr DWORD kRingSize = 4096;
constexpr DWORD kMaxFrames = 12;

struct Record {
    volatile LONG64 seq;
    DWORD op;              // 1=alloc 2=free 3=ntalloc 4=ntfree 5=rtllalloc 6=rtlrealloc 7=rtlfree
    SIZE_T size;
    DWORD protect;
    DWORD type;
    void *addr;
    void *frames[kMaxFrames];
    DWORD frameCount;
};

Record g_ring[kRingSize];
volatile LONG64 g_seq = 0;

const char *opName(DWORD op)
{
    switch (op) {
    case 1: return "alloc";
    case 2: return "free";
    case 3: return "ntalloc";
    case 4: return "ntfree";
    case 5: return "rtllalloc";
    case 6: return "rtlrealloc";
    case 7: return "rtlfree";
    default: return "unknown";
    }
}

// ---------------------------------------------------------------------------
// 安装护栏
// ---------------------------------------------------------------------------
// DetourTransactionCommit 期间 Detours 自己会调用 VirtualAlloc / RtlAllocateHeap,
// 那时 hook 已经生效, 会重入我们的处理函数。安装期间让 hook 直通。
volatile LONG g_installing = 0;

// ---------------------------------------------------------------------------
// 日志与符号
// ---------------------------------------------------------------------------
HMODULE g_module = nullptr;
HANDLE g_log = INVALID_HANDLE_VALUE;
CRITICAL_SECTION g_logLock;
bool g_logReady = false;
bool g_symReady = false;
wchar_t g_logPath[MAX_PATH * 2] = {0};

void initLog()
{
    if (g_logReady)
        return;
    DWORD n = GetEnvironmentVariableW(L"DHOOK_OUT", g_logPath, MAX_PATH * 2);
    if (n == 0 || n >= MAX_PATH * 2) {
        wchar_t self[MAX_PATH * 2] = {0};
        if (GetModuleFileNameW(g_module, self, MAX_PATH * 2)) {
            wchar_t *slash = wcsrchr(self, L'\\');
            if (slash)
                *slash = 0;
            _snwprintf_s(g_logPath, MAX_PATH * 2, _TRUNCATE, L"%ls\\dhook-%lu.jsonl",
                         self, (unsigned long)GetCurrentProcessId());
        }
    }
    if (!g_logPath[0])
        _snwprintf_s(g_logPath, MAX_PATH * 2, _TRUNCATE, L"dhook-%lu.jsonl",
                     (unsigned long)GetCurrentProcessId());
    g_log = CreateFileW(g_logPath, FILE_APPEND_DATA,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    InitializeCriticalSection(&g_logLock);
    g_logReady = true;
}

// 符号解析只能在刷新路径上做 (hook 内做会递归)
// 注意: SYMBOL_INFO 的 Name 只有 1 个字符, 必须和符号名缓冲区连续分配,
//       否则 SymFromAddr 往栈上越界写 -> 0xC0000409
void resolveSymbol(void *addr, char *out, size_t outLen)
{
    out[0] = 0;
    char symBuf[sizeof(SYMBOL_INFO) + 512];
    ZeroMemory(symBuf, sizeof(symBuf));
    SYMBOL_INFO *si = reinterpret_cast<SYMBOL_INFO *>(symBuf);
    si->SizeOfStruct = sizeof(SYMBOL_INFO);
    si->MaxNameLen = 511;
    __try {
        if (SymFromAddr(GetCurrentProcess(), (DWORD64)addr, nullptr, si))
            strncpy_s(out, outLen, si->Name, _TRUNCATE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[0] = 0;
    }
}

void initSymbols()
{
    if (g_symReady)
        return;
    char symPath[MAX_PATH * 2] = {0};
    DWORD n = GetEnvironmentVariableA("MEMTRACK_SYMBOL_PATH", symPath, sizeof(symPath));
    if (n == 0 || n >= sizeof(symPath)) {
        wchar_t self[MAX_PATH * 2] = {0};
        if (GetModuleFileNameW(nullptr, self, MAX_PATH * 2)) {
            wchar_t *slash = wcsrchr(self, L'\\');
            if (slash)
                *slash = 0;
            WideCharToMultiByte(CP_UTF8, 0, self, -1, symPath, sizeof(symPath), nullptr, nullptr);
        }
    }
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    if (!SymInitialize(GetCurrentProcess(), symPath, TRUE))
        return;
    g_symReady = true;
}

// ---------------------------------------------------------------------------
// hook 路径: 只做捕获, 零分配
// ---------------------------------------------------------------------------
void capture(DWORD op, SIZE_T size, DWORD protect, DWORD type, void *addr)
{
    if (g_installing)
        return;
    const LONG64 seq = InterlockedIncrement64(&g_seq);
    Record &rec = g_ring[seq % kRingSize];
    rec.op = op;
    rec.size = size;
    rec.protect = protect;
    rec.type = type;
    rec.addr = addr;
    // CaptureStackBackTrace 内部走 RtlCaptureStackBackTrace, 不分配内存
    rec.frameCount = CaptureStackBackTrace(1, kMaxFrames, rec.frames, nullptr);
    rec.seq = seq;
}

// ---------------------------------------------------------------------------
// 刷新路径: 符号化 + 落盘
// ---------------------------------------------------------------------------
void flushRecords(LONG64 fromSeq, LONG64 toSeq)
{
    if (!g_logReady)
        initLog();
    if (g_log == INVALID_HANDLE_VALUE)
        return;
    initSymbols();

    char line[4096];
    for (LONG64 s = fromSeq + 1; s <= toSeq; ++s) {
        Record &rec = g_ring[s % kRingSize];
        if (rec.seq != s)
            continue;   // 已被覆盖

        int off = _snprintf_s(line, sizeof(line), _TRUNCATE,
                              "{\"op\":\"%s\",\"size\":%llu,\"protect\":%u,\"type\":%u,\"addr\":\"%p\",\"stack\":[",
                              opName(rec.op), (unsigned long long)rec.size,
                              rec.protect, rec.type, rec.addr);
        if (off < 0)
            continue;
        for (DWORD i = 0; i < rec.frameCount; ++i) {
            char sym[512] = {0};
            if (g_symReady)
                resolveSymbol(rec.frames[i], sym, sizeof(sym));
            if (!sym[0]) {
                HMODULE mod = nullptr;
                char modName[MAX_PATH] = {0};
                if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                       | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       (LPCWSTR)rec.frames[i], &mod))
                    GetModuleFileNameA(mod, modName, MAX_PATH);
                _snprintf_s(sym, sizeof(sym), _TRUNCATE, "%s+0x%llX",
                            modName[0] ? modName : "?",
                            (unsigned long long)((char *)rec.frames[i] - (char *)mod));
            }
            // 转义
            char esc[1200];
            size_t o = 0;
            for (const char *p = sym; *p && o + 8 < sizeof(esc); ++p) {
                if (*p == '"' || *p == '\\') {
                    esc[o++] = '\\';
                    esc[o++] = *p;
                } else if ((unsigned char)*p < 0x20) {
                    o += (size_t)_snprintf_s(esc + o, sizeof(esc) - o, _TRUNCATE,
                                             "\\u%04x", (unsigned char)*p);
                } else {
                    esc[o++] = *p;
                }
            }
            esc[o] = 0;
            int w = _snprintf_s(line + off, sizeof(line) - off, _TRUNCATE,
                                "%s\"%s\"", i ? "," : "", esc);
            if (w < 0)
                break;
            off += w;
        }
        int w = _snprintf_s(line + off, sizeof(line) - off, _TRUNCATE, "]}\n");
        if (w < 0)
            continue;
        off += w;

        EnterCriticalSection(&g_logLock);
        DWORD written = 0;
        WriteFile(g_log, line, (DWORD)off, &written, nullptr);
        LeaveCriticalSection(&g_logLock);
    }
}

DWORD WINAPI flushThread(LPVOID)
{
    LONG64 last = 0;
    while (true) {
        Sleep(1000);
        const LONG64 cur = g_seq;
        if (cur > last)
            flushRecords(last, cur);
        last = cur;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// 被拦截的函数
// ---------------------------------------------------------------------------
using VirtualAlloc_t = LPVOID(WINAPI *)(SIZE_T, LPVOID, DWORD, DWORD);
using VirtualFree_t = BOOL(WINAPI *)(LPVOID, SIZE_T, DWORD);
using NtAlloc_t = LONG (NTAPI *)(void *, void **, ULONG_PTR, ULONG, ULONG, ULONG);
using NtFree_t = LONG (NTAPI *)(void *, void *, SIZE_T *, ULONG);
using RtlAlloc_t = void *(NTAPI *)(void *, ULONG, SIZE_T);
using RtlReAlloc_t = void *(NTAPI *)(void *, ULONG, void *, SIZE_T);
using RtlFree_t = BOOL(NTAPI *)(void *, ULONG, void *);

VirtualAlloc_t g_realVirtualAlloc = nullptr;
VirtualFree_t g_realVirtualFree = nullptr;
NtAlloc_t g_realNtAlloc = nullptr;
NtFree_t g_realNtFree = nullptr;
RtlAlloc_t g_realRtlAlloc = nullptr;
RtlReAlloc_t g_realRtlReAlloc = nullptr;
RtlFree_t g_realRtlFree = nullptr;

LPVOID WINAPI hookVirtualAlloc(SIZE_T size, LPVOID addr, DWORD type, DWORD protect)
{
    LPVOID p = g_realVirtualAlloc ? g_realVirtualAlloc(size, addr, type, protect) : nullptr;
    if (p)
        capture(1, size, protect, type, p);
    return p;
}

BOOL WINAPI hookVirtualFree(LPVOID addr, SIZE_T size, DWORD type)
{
    BOOL ok = g_realVirtualFree ? g_realVirtualFree(addr, size, type) : FALSE;
    if (ok)
        capture(2, size, 0, type, addr);
    return ok;
}

LONG NTAPI hookNtAllocateVirtualMemory(void *proc, void **base, ULONG_PTR size,
                                       ULONG type, ULONG protect, ULONG flags)
{
    LONG st = g_realNtAlloc ? g_realNtAlloc(proc, base, size, type, protect, flags)
                             : (LONG)0xC0000001;
    if (st >= 0 && base)
        capture(3, (SIZE_T)size, protect, type, *base);
    return st;
}

LONG NTAPI hookNtFreeVirtualMemory(void *proc, void **base, SIZE_T *size, ULONG type)
{
    LONG st = g_realNtFree ? g_realNtFree(proc, base, size, type) : (LONG)0xC0000001;
    if (st >= 0)
        capture(4, size ? (SIZE_T)*size : 0, 0, type, base ? *base : nullptr);
    return st;
}

void *NTAPI hookRtlAllocateHeap(void *heap, ULONG flags, SIZE_T size)
{
    void *p = g_realRtlAlloc ? g_realRtlAlloc(heap, flags, size) : nullptr;
    if (p)
        capture(5, size, 0, flags, p);
    return p;
}

void *NTAPI hookRtlReAllocateHeap(void *heap, ULONG flags, void *ptr, SIZE_T size)
{
    void *p = g_realRtlReAlloc ? g_realRtlReAlloc(heap, flags, ptr, size) : ptr;
    if (p)
        capture(6, size, 0, flags, p);
    return p;
}

BOOL NTAPI hookRtlFreeHeap(void *heap, ULONG flags, void *ptr)
{
    BOOL ok = g_realRtlFree ? g_realRtlFree(heap, flags, ptr) : FALSE;
    if (ok)
        capture(7, 0, 0, flags, ptr);
    return ok;
}

bool installHooks()
{
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!kernel32 || !ntdll)
        return false;

    g_realVirtualAlloc = (VirtualAlloc_t)GetProcAddress(kernel32, "VirtualAlloc");
    g_realVirtualFree = (VirtualFree_t)GetProcAddress(kernel32, "VirtualFree");
    g_realNtAlloc = (NtAlloc_t)GetProcAddress(ntdll, "NtAllocateVirtualMemory");
    g_realNtFree = (NtFree_t)GetProcAddress(ntdll, "NtFreeVirtualMemory");
    g_realRtlAlloc = (RtlAlloc_t)GetProcAddress(ntdll, "RtlAllocateHeap");
    g_realRtlReAlloc = (RtlReAlloc_t)GetProcAddress(ntdll, "RtlReAllocateHeap");
    g_realRtlFree = (RtlFree_t)GetProcAddress(ntdll, "RtlFreeHeap");

    InterlockedExchange(&g_installing, 1);
    if (DetourTransactionBegin() != NO_ERROR) {
        InterlockedExchange(&g_installing, 0);
        return false;
    }
    DetourUpdateThread(GetCurrentThread());
    if (g_realVirtualAlloc)
        DetourAttach(&(PVOID &)g_realVirtualAlloc, hookVirtualAlloc);
    if (g_realVirtualFree)
        DetourAttach(&(PVOID &)g_realVirtualFree, hookVirtualFree);
    // 注意: 不挂 ntdll!NtAllocateVirtualMemory / NtFreeVirtualMemory。
    // 实测 (Windows 11 26100): 这两个导出在新版系统上是转发桩, Detours 给它们
    // 生成的 trampoline 会让真实调用直接失败 (VirtualAlloc 返回 NULL),
    // 连带把 VirtualAlloc 路径也废掉。
    // 真正要抓的"大块分配"走 RtlAllocateHeap 就能覆盖 —— CRT 的 malloc/free
    // 全部经由 ntdll 的 RtlAllocateHeap 导出。
    // if (g_realNtAlloc)
    //     DetourAttach(&(PVOID &)g_realNtAlloc, hookNtAllocateVirtualMemory);
    // if (g_realNtFree)
    //     DetourAttach(&(PVOID &)g_realNtFree, hookNtFreeVirtualMemory);
    if (g_realRtlAlloc)
        DetourAttach(&(PVOID &)g_realRtlAlloc, hookRtlAllocateHeap);
    if (g_realRtlReAlloc)
        DetourAttach(&(PVOID &)g_realRtlReAlloc, hookRtlReAllocateHeap);
    if (g_realRtlFree)
        DetourAttach(&(PVOID &)g_realRtlFree, hookRtlFreeHeap);
    if (DetourTransactionCommit() != NO_ERROR) {
        InterlockedExchange(&g_installing, 0);
        return false;
    }
    InterlockedExchange(&g_installing, 0);
    return true;
}

void removeHooks()
{
    InterlockedExchange(&g_installing, 1);
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    if (g_realVirtualAlloc)
        DetourDetach(&(PVOID &)g_realVirtualAlloc, hookVirtualAlloc);
    if (g_realVirtualFree)
        DetourDetach(&(PVOID &)g_realVirtualFree, hookVirtualFree);
    // if (g_realNtAlloc)
    //     DetourDetach(&(PVOID &)g_realNtAlloc, hookNtAllocateVirtualMemory);
    // if (g_realNtFree)
    //     DetourDetach(&(PVOID &)g_realNtFree, hookNtFreeVirtualMemory);
    if (g_realRtlAlloc)
        DetourDetach(&(PVOID &)g_realRtlAlloc, hookRtlAllocateHeap);
    if (g_realRtlReAlloc)
        DetourDetach(&(PVOID &)g_realRtlReAlloc, hookRtlReAllocateHeap);
    if (g_realRtlFree)
        DetourDetach(&(PVOID &)g_realRtlFree, hookRtlFreeHeap);
    DetourTransactionCommit();
    InterlockedExchange(&g_installing, 0);
}

DWORD WINAPI initThread(LPVOID)
{
    Sleep(200);        // 等 loader lock 释放
    if (!installHooks())
        return 1;
    HANDLE th = CreateThread(nullptr, 0, flushThread, nullptr, 0, nullptr);
    if (th)
        CloseHandle(th);
    return 0;
}

} // namespace

extern "C" __declspec(dllexport) void WINAPI DhookStart()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    installHooks();
}

extern "C" __declspec(dllexport) void WINAPI DhookStop()
{
    const LONG64 cur = g_seq;
    flushRecords(0, cur);
    removeHooks();
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    switch (reason) {
    case DLL_PROCESS_ATTACH:
        g_module = module;
        DisableThreadLibraryCalls(module);
        {
            HANDLE th = CreateThread(nullptr, 0, initThread, nullptr, 0, nullptr);
            if (th)
                CloseHandle(th);
        }
        break;
    case DLL_PROCESS_DETACH:
        flushRecords(0, g_seq);
        removeHooks();
        break;
    default:
        break;
    }
    return TRUE;
}
