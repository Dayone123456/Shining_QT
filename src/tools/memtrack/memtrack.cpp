// memtrack —— 进程内分配点归因器 (实现)
//
// 核心手法: IAT 改写 (import address table patching)。
//   把每个已加载模块 IAT 里指向 RtlAllocateHeap / RtlReAllocateHeap /
//   RtlFreeHeap / VirtualAlloc / VirtualFree 的槽位换成我们的函数,
//   原始函数指针保存在本地, 转发过去。
//
//   为什么按"函数地址"匹配而不是按"DLL 名 + 函数名"匹配:
//   Windows 10 起这些 API 大量经由 API set 转发 (api-ms-win-core-memory-l1-1-0.dll
//   -> kernelbase.dll), 导入表里写的名字未必是 kernel32; 但 IAT 槽位里存的
//   最终地址是唯一的, 按地址匹配最稳。
//
// 覆盖范围:
//   RtlAllocateHeap  —— 几乎所有堆分配 (CRT malloc / C++ new / Qt 容器) 都走它
//   RtlReAllocateHeap, RtlFreeHeap —— 便于统计"还活着"的字节
//   VirtualAlloc     —— 大块内存 (纹理、图集、mmap 式缓冲)
//
// 已知盲区:
//   - 驱动/系统分配的显存、D3D11 驱动内部的提交
//   - 绕过 ntdll 的私有系统例程
//   - 栈上分配、寄存器分配不做统计
//   这些要用 memvad 的 VAD 视图交叉验证。

#include <windows.h>
#include <psapi.h>
#include <dbghelp.h>

#include "memtrack.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "dbghelp.lib")

namespace memtrack {
namespace {

constexpr int kMaxFrames = 32;

// 分级日志: 设 MEMTRACK_VERBOSE=1 打开, 用来定位启动阶段的崩溃点
bool verboseEnabled()
{
    static const bool enabled = []() {
        char buf[8] = {0};
        const DWORD n = GetEnvironmentVariableA("MEMTRACK_VERBOSE", buf, sizeof(buf));
        return n > 0 && n < sizeof(buf) && buf[0] != '0';
    }();
    return enabled;
}

void traceLog(const char *fmt, ...)
{
    if (!verboseEnabled())
        return;
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    fprintf(stderr, "[memtrack] %s\n", buffer);
    fflush(stderr);
}

// ---------------------------------------------------------------------------
// 原始函数类型
// ---------------------------------------------------------------------------
using PFN_RtlAllocateHeap = PVOID(WINAPI *)(HANDLE, DWORD, SIZE_T);
using PFN_RtlReAllocateHeap = PVOID(WINAPI *)(HANDLE, DWORD, PVOID, SIZE_T);
using PFN_RtlFreeHeap = BOOL(WINAPI *)(HANDLE, DWORD, PVOID);
using PFN_VirtualAlloc = LPVOID(WINAPI *)(LPVOID, SIZE_T, DWORD, DWORD);
using PFN_VirtualFree = BOOL(WINAPI *)(LPVOID, SIZE_T, DWORD);

PFN_RtlAllocateHeap g_origRtlAllocateHeap = nullptr;
PFN_RtlReAllocateHeap g_origRtlReAllocateHeap = nullptr;
PFN_RtlFreeHeap g_origRtlFreeHeap = nullptr;
PFN_VirtualAlloc g_origVirtualAlloc = nullptr;
PFN_VirtualFree g_origVirtualFree = nullptr;

// ---------------------------------------------------------------------------
// 记录
// ---------------------------------------------------------------------------
struct Record
{
    uint64_t addr = 0;
    uint64_t size = 0;
    uint64_t tick = 0;
    uint32_t tid = 0;
    uint32_t kind = 0;
    uint32_t frameStart = 0;
    uint32_t frameCount = 0;
    uint8_t freed = 0;
};

struct OptionsRuntime
{
    Options opt;
    uint64_t maxRecords = 50000;
    uint64_t mapCapacity = 1u << 18;   // 地址 -> 记录下标 的哈希表容量
};

OptionsRuntime g_rt;
std::mutex g_mutex;
std::vector<Record> g_records;
std::vector<uint64_t> g_frameArena;
std::atomic<bool> g_running{false};
std::atomic<uint64_t> g_dropped{0};
std::atomic<uint64_t> g_allocBytes{0};
std::atomic<uint64_t> g_liveBytes{0};
std::thread g_flushThread;
std::atomic<bool> g_stopRequested{false};
// 落盘期间暂停记录。落盘线程会自己分配内存(拷贝 vector、建字符串),
// 如果这些分配被记录, 就会在"持有 g_mutex 的状态下"重入 hook, 同一线程
// 第二次 lock 同一个 std::mutex -> MSVC 抛 std::system_error
// (resource deadlock) -> terminate -> 被测进程以 0xC0000409 崩掉。
// 详见 docs/windows-memory-investigation-report.md 的盲测实测记录。
std::atomic<bool> g_paused{false};

// 被改写的 IAT 槽位, 便于还原
struct PatchedSlot
{
    void **slot = nullptr;
    void *original = nullptr;
};
std::vector<PatchedSlot> g_patched;

// 栈帧跳过范围: DLL 模式下是我们自己的模块, 静态模式下是 hook 函数附近
std::vector<std::pair<uint64_t, uint64_t>> g_skipRanges;
bool g_hookHeap = true;
bool g_hookVirtual = true;

// ---------------------------------------------------------------------------
// 线程守卫
//
// 这里刻意 *不用* TLS (__declspec(thread) / thread_local):
//   1) 首次访问 thread_local 会触发 TLS 分配, 而 TLS 分配本身会调用
//      RtlAllocateHeap, 于是递归进 hook 自己;
//   2) 更要命的是实测发现: 线程退出过程中, CRT 还会继续 free 内存, 此时该线程的
//      TLS 块可能已经被释放, hook 里访问 TLS 变量会直接触发访问违例。
// 所以改成"线程 ID + 无锁槽位", 完全不依赖 TLS。
// ---------------------------------------------------------------------------
struct GuardSlot
{
    volatile LONG tid;
    volatile LONG depth;
};

constexpr int kGuardSlots = 128;
GuardSlot g_guards[kGuardSlots];

GuardSlot *acquireGuard()
{
    const LONG tid = static_cast<LONG>(GetCurrentThreadId());
    for (int i = 0; i < kGuardSlots; ++i) {
        GuardSlot &slot = g_guards[i];
        const LONG owner = slot.tid;
        if (owner == tid)
            return &slot;
        if (owner == 0 && InterlockedCompareExchange(&slot.tid, tid, 0) == 0)
            return &slot;
    }
    return nullptr;   // 线程数超上限: 放弃跟踪这一线程, 但不影响程序运行
}

// ---------------------------------------------------------------------------
// 地址 -> 记录下标 的开放寻址哈希表 (预先分配, 运行期不分配内存)
// ---------------------------------------------------------------------------
struct AddrMap
{
    std::vector<uint64_t> keys;
    std::vector<uint32_t> values;
    size_t mask = 0;
    size_t count = 0;

    void init(size_t capacity)
    {
        size_t cap = 1;
        while (cap < capacity)
            cap <<= 1;
        keys.assign(cap, 0);
        values.assign(cap, 0);
        mask = cap - 1;
        count = 0;
    }

    static uint64_t mix(uint64_t x)
    {
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccdULL;
        x ^= x >> 33;
        return x;
    }

    void insert(uint64_t key, uint32_t value)
    {
        size_t idx = static_cast<size_t>(mix(key)) & mask;
        for (;;) {
            if (keys[idx] == 0) {
                keys[idx] = key;
                values[idx] = value;
                ++count;
                return;
            }
            if (keys[idx] == key) {
                values[idx] = value;
                return;
            }
            idx = (idx + 1) & mask;
        }
    }

    bool find(uint64_t key, uint32_t &value) const
    {
        size_t idx = static_cast<size_t>(mix(key)) & mask;
        for (;;) {
            if (keys[idx] == 0)
                return false;
            if (keys[idx] == key) {
                value = values[idx];
                return true;
            }
            idx = (idx + 1) & mask;
        }
    }
};

AddrMap g_map;

// ---------------------------------------------------------------------------
// 栈捕获
// ---------------------------------------------------------------------------
std::string hexAddr(uint64_t addr)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%llX", static_cast<unsigned long long>(addr));
    return buf;
}

// 跟踪器自身代码所在的地址区间 (memtrack.cpp 里的函数在二进制里是连续的)。
// 归因时要把这些帧跳过, 否则"调用点"永远是 recordAllocation。
uint64_t g_trackerLow = 0;
uint64_t g_trackerHigh = 0;

bool isTrackerFrame(uint64_t addr)
{
    return g_trackerLow && addr >= g_trackerLow && addr <= g_trackerHigh;
}

bool addressInSkipRange(uint64_t addr)
{
    for (const auto &r : g_skipRanges) {
        if (addr >= r.first && addr < r.second)
            return true;
    }
    return false;
}

uint32_t captureFrames(uint64_t *out, int maxFrames)
{
    void *frames[kMaxFrames];
    const USHORT got = CaptureStackBackTrace(0, static_cast<DWORD>(kMaxFrames), frames, nullptr);
    uint32_t n = 0;
    bool skipping = true;   // 跳过开头属于跟踪器自身的帧
    for (USHORT i = 0; i < got && n < static_cast<uint32_t>(maxFrames); ++i) {
        const uint64_t a = reinterpret_cast<uint64_t>(frames[i]);
        if (skipping) {
            if (addressInSkipRange(a))
                continue;
            skipping = false;
        }
        out[n++] = a;
    }
    return n;
}

// ---------------------------------------------------------------------------
// 记录分配 / 释放
// ---------------------------------------------------------------------------
void recordAllocation(uint64_t addr, uint64_t size, uint32_t kind)
{
    if (size < g_rt.opt.minBytes)
        return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_records.size() >= g_rt.maxRecords) {
        g_dropped.fetch_add(1);
        return;
    }
    uint64_t frames[kMaxFrames];
    const int depth = static_cast<int>(g_rt.opt.stackDepth);
    const uint32_t n = captureFrames(frames, depth > 0 ? depth : 8);

    Record rec;
    rec.addr = addr;
    rec.size = size;
    rec.tick = GetTickCount64();
    rec.tid = GetCurrentThreadId();
    rec.kind = kind;
    rec.frameStart = static_cast<uint32_t>(g_frameArena.size());
    rec.frameCount = n;
    for (uint32_t i = 0; i < n; ++i)
        g_frameArena.push_back(frames[i]);

    const uint32_t index = static_cast<uint32_t>(g_records.size());
    g_records.push_back(rec);
    g_map.insert(addr, index);
    g_allocBytes.fetch_add(size);
    g_liveBytes.fetch_add(size);
}

void recordFree(uint64_t addr)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    uint32_t index = 0;
    if (!g_map.find(addr, index))
        return;
    if (index >= g_records.size())
        return;
    Record &rec = g_records[index];
    if (rec.freed)
        return;
    rec.freed = 1;
    const uint64_t size = rec.size;
    g_liveBytes.fetch_sub(size);
}

// ---------------------------------------------------------------------------
// hook 函数
// ---------------------------------------------------------------------------
PVOID WINAPI hookRtlAllocateHeap(HANDLE heap, DWORD flags, SIZE_T size)
{
    GuardSlot *guard = acquireGuard();
    if (!guard)
        return g_origRtlAllocateHeap(heap, flags, size);
    InterlockedIncrement(&guard->depth);
    PVOID p = g_origRtlAllocateHeap(heap, flags, size);
    // depth == 1 表示这是最外层调用; 嵌套调用 (例如分配器内部再分配) 不记录
    if (p && guard->depth == 1 && g_running.load() && !g_paused.load())
        recordAllocation(reinterpret_cast<uint64_t>(p), size, KindHeap);
    InterlockedDecrement(&guard->depth);
    return p;
}

PVOID WINAPI hookRtlReAllocateHeap(HANDLE heap, DWORD flags, PVOID base, SIZE_T size)
{
    GuardSlot *guard = acquireGuard();
    if (!guard)
        return g_origRtlReAllocateHeap(heap, flags, base, size);
    InterlockedIncrement(&guard->depth);
    PVOID p = g_origRtlReAllocateHeap(heap, flags, base, size);
    if (p && guard->depth == 1 && g_running.load() && !g_paused.load()) {
        if (base)
            recordFree(reinterpret_cast<uint64_t>(base));
        recordAllocation(reinterpret_cast<uint64_t>(p), size, KindHeap);
    }
    InterlockedDecrement(&guard->depth);
    return p;
}

BOOL WINAPI hookRtlFreeHeap(HANDLE heap, DWORD flags, PVOID base)
{
    GuardSlot *guard = acquireGuard();
    if (guard) {
        InterlockedIncrement(&guard->depth);
        if (guard->depth == 1 && base && g_running.load() && !g_paused.load())
            recordFree(reinterpret_cast<uint64_t>(base));
        InterlockedDecrement(&guard->depth);
    }
    return g_origRtlFreeHeap(heap, flags, base);
}

LPVOID WINAPI hookVirtualAlloc(LPVOID addr, SIZE_T size, DWORD type, DWORD protect)
{
    GuardSlot *guard = acquireGuard();
    if (!guard)
        return g_origVirtualAlloc(addr, size, type, protect);
    InterlockedIncrement(&guard->depth);
    LPVOID p = g_origVirtualAlloc(addr, size, type, protect);
    if (p && guard->depth == 1 && g_running.load() && !g_paused.load())
        recordAllocation(reinterpret_cast<uint64_t>(p), size, KindVirtual);
    InterlockedDecrement(&guard->depth);
    return p;
}

BOOL WINAPI hookVirtualFree(LPVOID addr, SIZE_T size, DWORD type)
{
    GuardSlot *guard = acquireGuard();
    if (guard) {
        InterlockedIncrement(&guard->depth);
        if (guard->depth == 1 && addr && g_running.load() && !g_paused.load())
            recordFree(reinterpret_cast<uint64_t>(addr));
        InterlockedDecrement(&guard->depth);
    }
    return g_origVirtualFree(addr, size, type);
}

// ---------------------------------------------------------------------------
// IAT 改写
// ---------------------------------------------------------------------------
// 环境变量开关: MEMTRACK_HOOK_HEAP / MEMTRACK_HOOK_VIRTUAL
// 用来二分定位"到底是哪个 hook 引起的问题"
bool hookEnabled(const char *name, bool defaultValue)
{
    char buf[8] = {0};
    const DWORD n = GetEnvironmentVariableA(name, buf, sizeof(buf));
    if (n == 0 || n >= sizeof(buf))
        return defaultValue;
    return buf[0] != '0';
}

void patchModule(HMODULE module)
{
    if (!module)
        return;
    traceLog("patch module %p", module);
    auto *base = reinterpret_cast<BYTE *>(module);
    auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return;
    auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return;
    const DWORD ddIndex = IMAGE_DIRECTORY_ENTRY_IMPORT;
    if (ddIndex >= nt->OptionalHeader.NumberOfRvaAndSizes)
        return;
    const IMAGE_DATA_DIRECTORY &dd = nt->OptionalHeader.DataDirectory[ddIndex];
    if (!dd.VirtualAddress || !dd.Size)
        return;

    auto *descriptor = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + dd.VirtualAddress);
    for (;; ++descriptor) {
        if (!descriptor->Name && !descriptor->FirstThunk)
            break;
        if (!descriptor->FirstThunk)
            continue;
        auto *iat = reinterpret_cast<void **>(base + descriptor->FirstThunk);
        for (size_t i = 0; i < 4096; ++i) {
            void *current = iat[i];
            if (!current)
                break;
            void *hook = nullptr;
            if (g_hookHeap && current == reinterpret_cast<void *>(g_origRtlAllocateHeap))
                hook = reinterpret_cast<void *>(&hookRtlAllocateHeap);
            else if (g_hookHeap && current == reinterpret_cast<void *>(g_origRtlReAllocateHeap))
                hook = reinterpret_cast<void *>(&hookRtlReAllocateHeap);
            else if (g_hookHeap && current == reinterpret_cast<void *>(g_origRtlFreeHeap))
                hook = reinterpret_cast<void *>(&hookRtlFreeHeap);
            else if (g_hookVirtual && current == reinterpret_cast<void *>(g_origVirtualAlloc))
                hook = reinterpret_cast<void *>(&hookVirtualAlloc);
            else if (g_hookVirtual && current == reinterpret_cast<void *>(g_origVirtualFree))
                hook = reinterpret_cast<void *>(&hookVirtualFree);
            if (!hook)
                continue;
            if (current == hook)
                continue;   // 已经改过
            DWORD oldProtect = 0;
            const BOOL writable = VirtualProtect(&iat[i], sizeof(void *), PAGE_READWRITE, &oldProtect);
            iat[i] = hook;
            if (writable)
                VirtualProtect(&iat[i], sizeof(void *), oldProtect, &oldProtect);
            g_patched.push_back({&iat[i], current});
        }
    }
}

// IAT 改写过程中一旦踩到异常映射的内存, 会直接杀掉整个进程,
// 这里用 SEH 兜住, 至少还能把原因打出来。
LONG WINAPI patchExceptionFilter(EXCEPTION_POINTERS *info)
{
    if (info && info->ExceptionRecord) {
        traceLog("改写 IAT 时触发异常: code=0x%08X addr=%p",
                 info->ExceptionRecord->ExceptionCode,
                 info->ExceptionRecord->ExceptionAddress);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

void patchAllModules();

// 注意: 含 __try 的函数不能有需要展开的对象, 所以单独拆一个壳出来
void patchAllModulesSafe()
{
    __try {
        patchAllModules();
    } __except (patchExceptionFilter(GetExceptionInformation())) {
        traceLog("改写 IAT 失败, 已跳过 (其余功能仍可用)");
    }
}

void patchAllModules()
{
    traceLog("开始枚举模块");
    HMODULE mods[2048];
    DWORD needed = 0;
    if (!EnumProcessModulesEx(GetCurrentProcess(), mods, sizeof(mods), &needed, LIST_MODULES_ALL))
        return;
    const DWORD count = needed / sizeof(HMODULE);
    for (DWORD i = 0; i < count; ++i)
        patchModule(mods[i]);
}

void unpatchAllModules()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const PatchedSlot &p : g_patched) {
        DWORD oldProtect = 0;
        const BOOL writable = VirtualProtect(p.slot, sizeof(void *), PAGE_READWRITE, &oldProtect);
        *p.slot = p.original;
        if (writable)
            VirtualProtect(p.slot, sizeof(void *), oldProtect, &oldProtect);
    }
    g_patched.clear();
}

// ---------------------------------------------------------------------------
// 符号化
// ---------------------------------------------------------------------------
struct SymbolInfo
{
    std::string module;
    std::string symbol;
    std::string file;
    uint32_t line = 0;
};

class Symbolizer
{
public:
    bool init(const std::string &searchPath)
    {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES
                      | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_INCLUDE_32BIT_MODULES);
        std::string path = searchPath;
        if (path.empty()) {
            // 默认用主 exe 所在目录当符号搜索路径: PDB 一般就放在 exe 旁边
            wchar_t exePath[MAX_PATH * 2] = {0};
            if (GetModuleFileNameW(nullptr, exePath, MAX_PATH * 2)) {
                const std::wstring w(exePath);
                const size_t slash = w.find_last_of(L"\\/");
                if (slash != std::wstring::npos)
                    path.assign(w.begin(), w.begin() + static_cast<long>(slash));
            }
        }
        const char *symbolPath = path.empty() ? nullptr : path.c_str();
        m_ok = SymInitialize(GetCurrentProcess(), symbolPath, TRUE) != FALSE;
        if (!m_ok)
            traceLog("SymInitialize 失败 (错误 %lu), 符号路径=%s", GetLastError(),
                     symbolPath ? symbolPath : "(默认)");
        else
            traceLog("SymInitialize 成功, 符号路径=%s", symbolPath ? symbolPath : "(默认)");
        return m_ok;
    }

    void shutdown()
    {
        if (m_ok) {
            SymCleanup(GetCurrentProcess());
            m_ok = false;
        }
    }

    // 返回值拷贝: unordered_map 扩容会让指针失效, 拷贝更安全
    SymbolInfo resolve(uint64_t addr)
    {
        auto it = m_cache.find(addr);
        if (it != m_cache.end())
            return it->second;
        SymbolInfo info;
        if (m_ok) {
            // ANSI 版 DbgHelp 接口: 结构体里自带 Name 缓冲
            char nameBuf[sizeof(SYMBOL_INFO) + 1024];
            ZeroMemory(nameBuf, sizeof(nameBuf));
            SYMBOL_INFO *sym = reinterpret_cast<SYMBOL_INFO *>(nameBuf);
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            sym->MaxNameLen = 1024;
            DWORD64 disp = 0;
            if (SymFromAddr(GetCurrentProcess(), static_cast<DWORD64>(addr), &disp, sym))
                info.symbol = sym->Name ? sym->Name : "";
            IMAGEHLP_LINE64 line;
            ZeroMemory(&line, sizeof(line));
            line.SizeOfStruct = sizeof(line);
            DWORD lineDisp = 0;
            if (SymGetLineFromAddr64(GetCurrentProcess(), static_cast<DWORD64>(addr),
                                      &lineDisp, &line)) {
                info.file = line.FileName ? line.FileName : "";
                info.line = line.LineNumber;
            }
            IMAGEHLP_MODULE64 mod;
            ZeroMemory(&mod, sizeof(mod));
            mod.SizeOfStruct = sizeof(mod);
            if (SymGetModuleInfo64(GetCurrentProcess(), static_cast<DWORD64>(addr), &mod))
                info.module = mod.ModuleName ? mod.ModuleName : "";
        }
        if (info.module.empty())
            info.module = "?";
        m_cache.emplace(addr, info);
        return info;
    }

private:
    bool m_ok = false;
    std::unordered_map<uint64_t, SymbolInfo> m_cache;
};

// ---------------------------------------------------------------------------
// 落盘
// ---------------------------------------------------------------------------
std::string jsonEscape(const std::string &s)
{
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                out += buf;
            } else {
                out += c;
            }
        }
    }
    // 连同外层引号一起返回 (JSON 字符串字面量)
    return std::string("\"") + out + "\"";
}

bool writeFileAtomic(const std::string &path, const std::string &content)
{
    const std::string tmp = path + ".tmp";
    {
        FILE *f = nullptr;
        if (fopen_s(&f, tmp.c_str(), "wb") != 0 || !f)
            return false;
        fwrite(content.data(), 1, content.size(), f);
        fclose(f);
    }
    return MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

std::string humanBytes(uint64_t bytes)
{
    char buf[64];
    const double kb = static_cast<double>(bytes) / 1024.0;
    const double mb = kb / 1024.0;
    const double gb = mb / 1024.0;
    if (gb >= 1.0)
        std::snprintf(buf, sizeof(buf), "%.2f GB", gb);
    else if (mb >= 1.0)
        std::snprintf(buf, sizeof(buf), "%.2f MB", mb);
    else if (kb >= 1.0)
        std::snprintf(buf, sizeof(buf), "%.1f KB", kb);
    else
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    return buf;
}

bool isSystemModule(const std::string &module)
{
    static const char *kSystem[] = {"ntdll", "kernel32", "kernelbase", "ucrtbase", "vcruntime",
                                    "msvcrt", "api-ms-win", "rpcrt4", "user32", "gdi32"};
    std::string lower = module;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char *s : kSystem) {
        const size_t len = std::strlen(s);
        if (lower.size() >= len && lower.compare(0, len, s) == 0)
            return true;
    }
    return false;
}

} // namespace

// ---------------------------------------------------------------------------
// 公共接口
// ---------------------------------------------------------------------------
bool start(const Options &options)
{
    if (g_running.load())
        return true;

    g_rt.opt = options;
    if (g_rt.opt.stackDepth <= 0)
        g_rt.opt.stackDepth = 24;
    if (g_rt.opt.stackDepth > kMaxFrames)
        g_rt.opt.stackDepth = kMaxFrames;

    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    if (!ntdll || !kernel32)
        return false;

    g_origRtlAllocateHeap = reinterpret_cast<PFN_RtlAllocateHeap>(
        reinterpret_cast<void *>(GetProcAddress(ntdll, "RtlAllocateHeap")));
    g_origRtlReAllocateHeap = reinterpret_cast<PFN_RtlReAllocateHeap>(
        reinterpret_cast<void *>(GetProcAddress(ntdll, "RtlReAllocateHeap")));
    g_origRtlFreeHeap = reinterpret_cast<PFN_RtlFreeHeap>(
        reinterpret_cast<void *>(GetProcAddress(ntdll, "RtlFreeHeap")));
    g_origVirtualAlloc = reinterpret_cast<PFN_VirtualAlloc>(
        reinterpret_cast<void *>(GetProcAddress(kernel32, "VirtualAlloc")));
    g_origVirtualFree = reinterpret_cast<PFN_VirtualFree>(
        reinterpret_cast<void *>(GetProcAddress(kernel32, "VirtualFree")));
    if (!g_origRtlAllocateHeap || !g_origRtlFreeHeap)
        return false;
    traceLog("原始函数已解析: RtlAllocateHeap=%p VirtualAlloc=%p",
             (void *)g_origRtlAllocateHeap, (void *)g_origVirtualAlloc);

    // 跳过范围: 以独立 DLL 形式加载时整个模块都可以跳过;
    // 静态链接进宿主 exe 时不能整段跳过, 改为精确跳过 hook 函数附近的帧。
    g_skipRanges.clear();
    HMODULE selfModule = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                            | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&start), &selfModule)) {
        wchar_t selfPath[MAX_PATH * 2];
        if (GetModuleFileNameW(selfModule, selfPath, MAX_PATH * 2)) {
            std::wstring wp(selfPath);
            const std::string selfFile(wp.begin(), wp.end());
            const bool standaloneDll = selfFile.size() > 4 &&
                _stricmp(selfFile.c_str() + selfFile.size() - 4, ".dll") == 0;
            if (standaloneDll) {
                MODULEINFO mi;
                ZeroMemory(&mi, sizeof(mi));
                if (GetModuleInformation(GetCurrentProcess(), selfModule, &mi, sizeof(mi))) {
                    g_skipRanges.push_back({reinterpret_cast<uint64_t>(mi.lpBaseOfDll),
                                            reinterpret_cast<uint64_t>(mi.lpBaseOfDll) + mi.SizeOfImage});
                }
            }
        }
    }
    if (g_skipRanges.empty()) {
        const uint64_t probes[] = {reinterpret_cast<uint64_t>(&hookRtlAllocateHeap),
                                   reinterpret_cast<uint64_t>(&hookRtlReAllocateHeap),
                                   reinterpret_cast<uint64_t>(&hookRtlFreeHeap),
                                   reinterpret_cast<uint64_t>(&hookVirtualAlloc),
                                   reinterpret_cast<uint64_t>(&hookVirtualFree)};
        for (uint64_t p : probes)
            g_skipRanges.push_back({p, p + 0x40});
    }

    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_records.clear();
        g_frameArena.clear();
        g_records.reserve(g_rt.maxRecords);
        g_frameArena.reserve(static_cast<size_t>(g_rt.maxRecords) * 16);
        g_map.init(static_cast<size_t>(g_rt.mapCapacity));
    }
    g_dropped.store(0);
    g_allocBytes.store(0);
    g_liveBytes.store(0);
    g_stopRequested.store(false);

    // 记录跟踪器自身函数的地址区间
    {
        const uintptr_t probes[] = {
            reinterpret_cast<uintptr_t>(&recordAllocation),
            reinterpret_cast<uintptr_t>(&recordFree),
            reinterpret_cast<uintptr_t>(&captureFrames),
            reinterpret_cast<uintptr_t>(&hookRtlAllocateHeap),
            reinterpret_cast<uintptr_t>(&hookRtlReAllocateHeap),
            reinterpret_cast<uintptr_t>(&hookRtlFreeHeap),
            reinterpret_cast<uintptr_t>(&hookVirtualAlloc),
            reinterpret_cast<uintptr_t>(&hookVirtualFree),
        };
        uintptr_t low = probes[0];
        uintptr_t high = probes[0];
        for (uintptr_t p : probes) {
            if (p < low)
                low = p;
            if (p > high)
                high = p;
        }
        g_trackerLow = static_cast<uint64_t>(low) - 0x200;
        g_trackerHigh = static_cast<uint64_t>(high) + 0x200;
        traceLog("跟踪器代码区间: 0x%llX - 0x%llX",
                 static_cast<unsigned long long>(g_trackerLow),
                 static_cast<unsigned long long>(g_trackerHigh));
    }

    g_hookHeap = hookEnabled("MEMTRACK_HOOK_HEAP", true);
    g_hookVirtual = hookEnabled("MEMTRACK_HOOK_VIRTUAL", true)
                    && g_rt.opt.hookVirtualAlloc;
    traceLog("hook 开关: heap=%d virtual=%d", g_hookHeap ? 1 : 0, g_hookVirtual ? 1 : 0);

    g_running.store(true);
    // 开关: 只记录不改写 (用于排查"改写 IAT 本身是否引入问题")
    char noHook[8] = {0};
    const DWORD noHookLen = GetEnvironmentVariableA("MEMTRACK_NO_HOOK", noHook, sizeof(noHook));
    if (noHookLen > 0 && noHookLen < sizeof(noHook) && noHook[0] == '1') {
        traceLog("MEMTRACK_NO_HOOK=1, 跳过 IAT 改写");
        return true;
    }
    traceLog("开始改写 IAT");
    patchAllModulesSafe();
    traceLog("IAT 改写完成");

    if (g_rt.opt.flushIntervalSec > 0) {
        g_flushThread = std::thread([]() {
            while (!g_stopRequested.load()) {
                for (int i = 0; i < g_rt.opt.flushIntervalSec * 10 && !g_stopRequested.load(); ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                if (g_stopRequested.load())
                    break;
                if (!g_rt.opt.outputPath.empty())
                    dump(g_rt.opt.outputPath);
            }
        });
    }
    return true;
}

void stop()
{
    if (!g_running.load())
        return;
    g_stopRequested.store(true);
    if (g_flushThread.joinable())
        g_flushThread.join();
    g_running.store(false);
    unpatchAllModules();
    if (!g_rt.opt.outputPath.empty())
        dump(g_rt.opt.outputPath);
}

uint64_t recordedCount()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_records.size();
}

uint64_t recordedBytes()
{
    return g_allocBytes.load();
}

uint64_t liveBytes()
{
    return g_liveBytes.load();
}

uint64_t droppedCount()
{
    return g_dropped.load();
}

void dump(const std::string &path)
{
    if (path.empty())
        return;

    // 落盘期间暂停记录 (原因见 g_paused 的注释)。用 RAII 保证任何出口都会恢复。
    struct PauseGuard
    {
        std::atomic<bool> &flag;
        explicit PauseGuard(std::atomic<bool> &f) : flag(f) { flag.store(true); }
        ~PauseGuard() { flag.store(false); }
    } pauseGuard(g_paused);

    std::vector<Record> records;
    std::vector<uint64_t> arena;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        // 先 reserve 再 assign: reserve 触发的分配因为 g_paused 已开不会被记录,
        // 也就不会在持锁状态下重入 hook; assign 不会再次分配。
        records.reserve(g_records.size());
        arena.reserve(g_frameArena.size());
        records.assign(g_records.begin(), g_records.end());
        arena.assign(g_frameArena.begin(), g_frameArena.end());
    }

    Symbolizer symbolizer;
    const bool symOk = g_rt.opt.symbolize ? symbolizer.init(g_rt.opt.symbolPath) : false;

    // 汇总: 按"最靠近调用者的应用帧"归组
    struct Site
    {
        std::string key;
        std::string module;
        std::string symbol;
        uint64_t bytes = 0;
        uint64_t live = 0;
        uint64_t count = 0;
        std::vector<uint64_t> sampleFrames;
    };
    std::vector<Site> sites;
    std::map<std::string, size_t> siteIndex;

    for (const Record &rec : records) {
        std::string module;
        std::string symbol;
        for (uint32_t i = 0; i < rec.frameCount; ++i) {
            const uint64_t a = arena[rec.frameStart + i];
            if (isTrackerFrame(a))
                continue;   // 跳过跟踪器自己的帧
            SymbolInfo si;
            const bool hasSym = symOk;
            if (hasSym)
                si = symbolizer.resolve(a);
            const std::string mod = hasSym ? si.module : std::string("?");
            if (isSystemModule(mod))
                continue;
            module = mod;
            symbol = hasSym ? si.symbol : hexAddr(a);
            break;
        }
        const std::string key = module + "!" + symbol;
        auto it = siteIndex.find(key);
        if (it == siteIndex.end()) {
            Site s;
            s.key = key;
            s.module = module;
            s.symbol = symbol;
            for (uint32_t i = 0; i < rec.frameCount && i < 8; ++i)
                s.sampleFrames.push_back(arena[rec.frameStart + i]);
            siteIndex[key] = sites.size();
            sites.push_back(s);
            it = siteIndex.find(key);
        }
        Site &s = sites[it->second];
        s.bytes += rec.size;
        s.count += 1;
        if (!rec.freed)
            s.live += rec.size;
    }
    std::sort(sites.begin(), sites.end(), [](const Site &a, const Site &b) { return a.bytes > b.bytes; });

    // ---- JSON ----
    // 用 ostringstream 拼装: 避免 "字面量 + std::string" 这种无效表达式
    std::ostringstream jsonOut;
    jsonOut << "{\n";
    jsonOut << "  \"schema\": \"memtrack/1\",\n";
    jsonOut << "  \"pid\": " << GetCurrentProcessId() << ",\n";
    jsonOut << "  \"minBytes\": " << g_rt.opt.minBytes << ",\n";
    jsonOut << "  \"totals\": {\"records\": " << records.size()
            << ", \"allocBytes\": " << g_allocBytes.load()
            << ", \"liveBytes\": " << g_liveBytes.load()
            << ", \"dropped\": " << g_dropped.load() << "},\n";

    jsonOut << "  \"sites\": [\n";
    for (size_t i = 0; i < sites.size(); ++i) {
        const Site &s = sites[i];
        jsonOut << "    {\"key\": " << jsonEscape(s.key) << ", \"bytes\": " << s.bytes
                << ", \"liveBytes\": " << s.live
                << ", \"count\": " << s.count << ", \"stack\": [";
        for (size_t k = 0; k < s.sampleFrames.size(); ++k) {
            if (k)
                jsonOut << ", ";
            SymbolInfo si;
            const bool hasSym = symOk;
            if (hasSym)
                si = symbolizer.resolve(s.sampleFrames[k]);
            jsonOut << "{\"addr\": \"" << hexAddr(s.sampleFrames[k]) << "\"";
            if (hasSym) {
                jsonOut << ", \"module\": " << jsonEscape(si.module);
                jsonOut << ", \"symbol\": " << jsonEscape(si.symbol);
                if (!si.file.empty()) {
                    jsonOut << ", \"file\": " << jsonEscape(si.file);
                    jsonOut << ", \"line\": " << si.line;
                }
            }
            jsonOut << "}";
        }
        jsonOut << "]}";
        if (i + 1 < sites.size())
            jsonOut << ",";
        jsonOut << "\n";
    }
    jsonOut << "  ],\n";

    jsonOut << "  \"allocations\": [\n";
    for (size_t i = 0; i < records.size(); ++i) {
        const Record &rec = records[i];
        jsonOut << "    {\"addr\": " << rec.addr
                << ", \"size\": " << rec.size
                << ", \"kind\": \"" << (rec.kind == KindVirtual ? "VirtualAlloc" : "RtlAllocateHeap")
                << "\", \"tid\": " << rec.tid
                << ", \"tick\": " << rec.tick
                << ", \"freed\": " << (rec.freed ? "true" : "false")
                << ", \"stack\": [";
        for (uint32_t k = 0; k < rec.frameCount; ++k) {
            if (k)
                jsonOut << ", ";
            const uint64_t a = arena[rec.frameStart + k];
            SymbolInfo si;
            const bool hasSym = symOk;
            if (hasSym)
                si = symbolizer.resolve(a);
            jsonOut << "{\"addr\": " << a;
            if (hasSym) {
                jsonOut << ", \"module\": " << jsonEscape(si.module);
                jsonOut << ", \"symbol\": " << jsonEscape(si.symbol);
            }
            jsonOut << "}";
        }
        jsonOut << "]}";
        if (i + 1 < records.size())
            jsonOut << ",";
        jsonOut << "\n";
    }
    jsonOut << "  ]\n}\n";
    const std::string json = jsonOut.str();

    writeFileAtomic(path, json);

    // ---- 文本摘要 ----
    {
        const std::string txtPath = path + ".txt";
        std::ostringstream txt;
        txt << "==== memtrack 分配归因摘要 ====\n";
        txt << "记录条数: " << records.size()
            << "  总分配: " << humanBytes(g_allocBytes.load())
            << "  仍存活: " << humanBytes(g_liveBytes.load())
            << "  丢弃: " << g_dropped.load() << "\n";
        txt << "阈值: >= " << humanBytes(g_rt.opt.minBytes) << "\n";
        txt << "符号化: " << (symOk ? "已启用" : "未启用 (缺少 PDB 或被禁用)") << "\n\n";
        txt << "---- 按调用点汇总 (按分配总量) ----\n";
        size_t n = 0;
        for (const Site &s : sites) {
            if (n++ >= 30)
                break;
            txt << "[" << humanBytes(s.bytes) << " / 存活 " << humanBytes(s.live) << " / "
                << s.count << " 次] " << s.key << "\n";
            for (size_t k = 0; k < s.sampleFrames.size() && k < 6; ++k) {
                SymbolInfo si;
                const bool hasSym = symOk;
                if (hasSym)
                    si = symbolizer.resolve(s.sampleFrames[k]);
                txt << "      " << hexAddr(s.sampleFrames[k]);
                if (hasSym)
                    txt << "  " << si.module << "!" << si.symbol;
                txt << "\n";
            }
        }
        writeFileAtomic(txtPath, txt.str());
    }

    symbolizer.shutdown();
}

} // namespace memtrack
