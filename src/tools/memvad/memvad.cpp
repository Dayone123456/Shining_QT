// memvad —— Windows 用户态虚拟地址 (VAD) 快照 / 差分 / 守望工具
//
// 定位思路: 把"提交量 (Commit) 不知道花在哪" 变成
//   "哪些地址区间是已提交的、它们属于什么类别 (堆/映像/映射文件/保留)、
//    有多少物理页真的驻留在里面、这些地址在两次快照之间怎么变化的"。
//
// 与 Sysinternals VMMap 的关系: 本工具不依赖 VMMap, 也不需要管理员权限,
// 可以附加到任意同用户 PID; 但它只提供"地址 + 类别"视角,
// "这个地址是谁分配的" 需要配合 memtrack (见 ../memtrack) 的调用栈归因。
//
// 编译: 纯 Win32 + C++17, 不依赖 Qt。
#include <windows.h>
#define PSAPI_VERSION 2
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "psapi.lib")

namespace {

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------
// 宽字符串 -> 窄字符串 (逐字符窄化, 避免 MSVC 的 C4244 噪音)
std::string narrow(const std::wstring &w)
{
    std::string s;
    s.reserve(w.size());
    for (wchar_t c : w)
        s += static_cast<char>(c);
    return s;
}

std::string hex(uint64_t v)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%llX", static_cast<unsigned long long>(v));
    return buf;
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

std::string nowIso()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

const char *stateName(DWORD s)
{
    switch (s) {
    case MEM_COMMIT:  return "MEM_COMMIT";
    case MEM_RESERVE: return "MEM_RESERVE";
    case MEM_FREE:    return "MEM_FREE";
    default:          return "?";
    }
}

const char *typeName(DWORD t)
{
    switch (t) {
    case MEM_PRIVATE: return "MEM_PRIVATE";
    case MEM_MAPPED:  return "MEM_MAPPED";
    case MEM_IMAGE:   return "MEM_IMAGE";
    default:          return "?";
    }
}

const char *protectName(DWORD p)
{
    switch (p & 0xFF) {
    case PAGE_NOACCESS:      return "NOACCESS";
    case PAGE_READONLY:      return "R";
    case PAGE_READWRITE:     return "RW";
    case PAGE_WRITECOPY:     return "WC";
    case PAGE_EXECUTE:       return "X";
    case PAGE_EXECUTE_READ:  return "XR";
    case PAGE_EXECUTE_READWRITE: return "XRW";
    case PAGE_EXECUTE_WRITECOPY: return "XWC";
    case PAGE_GUARD:         return "GUARD";
    case PAGE_NOCACHE:       return "NOCACHE";
    case PAGE_WRITECOMBINE:  return "COMBINE";
    default:                 return "?";
    }
}

// ---------------------------------------------------------------------------
// 数据模型
// ---------------------------------------------------------------------------
struct ModuleInfo
{
    uint64_t base = 0;
    uint64_t size = 0;
    std::string path;
};

struct Region
{
    uint64_t base = 0;
    uint64_t size = 0;
    DWORD state = 0;
    DWORD type = 0;
    DWORD protect = 0;
    std::string category;   // Image / Mapped File / Shared / Private RW / ...
    std::string module;     // MEM_IMAGE 归属的模块名
    std::string file;       // 映射文件名
    uint64_t resident = 0;  // 该区域内驻留的物理页字节数
    bool stack = false;     // 是否包含线程栈
};

struct CategoryStat
{
    uint64_t regions = 0;
    uint64_t committed = 0;
    uint64_t reserved = 0;
    uint64_t resident = 0;
};

struct Snapshot
{
    std::string schema = "memvad/1";
    std::string time;
    uint32_t pid = 0;
    std::string processName;
    std::string exePath;

    // 进程级总量
    uint64_t workingSet = 0;
    uint64_t peakWorkingSet = 0;
    uint64_t privateUsage = 0;
    uint64_t pagefileUsage = 0;

    // 地址空间汇总 (由区域统计得出)
    uint64_t virtualTotal = 0;
    uint64_t committed = 0;
    uint64_t reserved = 0;
    uint64_t privateCommit = 0;
    uint64_t imageCommit = 0;
    uint64_t mappedCommit = 0;
    uint64_t residentTotal = 0;
    uint64_t regionCount = 0;

    uint64_t handleCount = 0;
    uint64_t threadCount = 0;
    uint64_t moduleCount = 0;

    std::vector<ModuleInfo> modules;
    std::vector<Region> regions;
    std::map<std::string, CategoryStat> categories;
};

// ---------------------------------------------------------------------------
// 附加目标进程
// ---------------------------------------------------------------------------
class Target
{
public:
    ~Target()
    {
        if (m_hProcess && m_ownHandle)
            CloseHandle(m_hProcess);
    }

    bool attachSelf()
    {
        m_hProcess = GetCurrentProcess();
        m_pid = GetCurrentProcessId();
        m_ownHandle = false;   // 伪句柄, 不能 CloseHandle
        return true;
    }

    bool attachPid(uint32_t pid)
    {
        m_hProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!m_hProcess)
            m_hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!m_hProcess)
            return false;
        m_pid = pid;
        m_ownHandle = true;
        return true;
    }

    bool attachByName(const std::string &exeName)
    {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE)
            return false;
        PROCESSENTRY32 pe;
        ZeroMemory(&pe, sizeof(pe));
        pe.dwSize = sizeof(pe);
        uint32_t found = 0;
        if (Process32First(snap, &pe)) {
            do {
                if (exeName.empty() || _stricmp(pe.szExeFile, exeName.c_str()) == 0) {
                    found = pe.th32ProcessID;
                    break;
                }
            } while (Process32Next(snap, &pe));
        }
        CloseHandle(snap);
        if (!found)
            return false;
        return attachPid(found);
    }

    bool valid() const { return m_hProcess != nullptr; }
    HANDLE handle() const { return m_hProcess; }
    uint32_t pid() const { return m_pid; }

private:
    HANDLE m_hProcess = nullptr;
    uint32_t m_pid = 0;
    bool m_ownHandle = false;
};

// ---------------------------------------------------------------------------
// 线程栈指针 -> 标记栈区域
// ---------------------------------------------------------------------------
std::vector<uint64_t> collectStackPointers(HANDLE hProcess)
{
    std::vector<uint64_t> pointers;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return pointers;
    THREADENTRY32 te;
    ZeroMemory(&te, sizeof(te));
    te.dwSize = sizeof(te);
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID != GetProcessId(hProcess))
                continue;
            HANDLE th = OpenThread(THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
            if (!th)
                continue;
            CONTEXT ctx;
            ZeroMemory(&ctx, sizeof(ctx));
            ctx.ContextFlags = CONTEXT_CONTROL;
            if (GetThreadContext(th, &ctx)) {
#ifdef _M_X64
                pointers.push_back(static_cast<uint64_t>(ctx.Rsp));
#else
                pointers.push_back(static_cast<uint64_t>(ctx.Esp));
#endif
            }
            CloseHandle(th);
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    return pointers;
}

// ---------------------------------------------------------------------------
// 工作集 -> 每个驻留页段 (用于统计每个 VAD 里真正驻留的字节)
// ---------------------------------------------------------------------------
struct WsRun
{
    uint64_t address = 0;
    uint64_t pages = 0;
};

// 注意 (实测结论): 现代 SDK 的 PSAPI_WORKING_SET_BLOCK 里 VirtualPage 是
// "页框号"(地址 >> 12), 且每个条目恰好代表 1 个驻留页 (不是一段)。
// 缓冲区不够时 QueryWorkingSet 返回 FALSE + ERROR_BAD_LENGTH, 但不会告诉你
// 需要多大, 所以只能按倍数放大重试。
bool collectWorkingSetRuns(HANDLE hProcess, std::vector<WsRun> &runs, uint64_t &residentTotal)
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uint64_t pageSize = si.dwPageSize;

    size_t bufferSize = 4u << 20;   // 4 MB 起步
    std::vector<unsigned char> buffer;
    for (int attempt = 0; attempt < 8; ++attempt) {
        buffer.assign(bufferSize, 0);
        if (QueryWorkingSet(hProcess, buffer.data(), static_cast<DWORD>(buffer.size()))) {
            const PSAPI_WORKING_SET_INFORMATION *info =
                reinterpret_cast<const PSAPI_WORKING_SET_INFORMATION *>(buffer.data());
            const ULONG count = static_cast<ULONG>(info->NumberOfEntries);
            runs.clear();
            runs.reserve(count);
            residentTotal = 0;
            for (ULONG i = 0; i < count; ++i) {
                const PSAPI_WORKING_SET_BLOCK &block = info->WorkingSetInfo[i];
                const uint64_t address = static_cast<uint64_t>(block.VirtualPage) * pageSize;
                if (!address)
                    continue;
                runs.push_back({address, 1});
                residentTotal += pageSize;
            }
            std::sort(runs.begin(), runs.end(),
                      [](const WsRun &a, const WsRun &b) { return a.address < b.address; });
            return true;
        }
        if (GetLastError() != ERROR_BAD_LENGTH)
            break;
        bufferSize *= 4;
    }
    return false;
}

// ---------------------------------------------------------------------------
// 远程进程堆段探测 (尽力而为)
// RtlQueryProcessDebugInformation 是 ntdll 未公开但长期稳定的接口, 结构布局随
// Windows 版本变动, 所以这里做严格合理性校验, 解析失败就放弃, 绝不影响被测进程。
// ---------------------------------------------------------------------------
struct HeapSegment
{
    uint64_t base = 0;
    uint64_t bytes = 0;
};

bool collectRemoteHeapSegments(uint32_t pid, std::vector<HeapSegment> &out)
{
    typedef PVOID (WINAPI *PFN_RtlCreateQueryDebugBuffer)(ULONG, ULONG, ULONG *);
    typedef NTSTATUS (WINAPI *PFN_RtlQueryProcessDebugInformation)(ULONG, ULONG, PVOID, ULONG);
    typedef ULONG (WINAPI *PFN_RtlDestroyQueryDebugBuffer)(PVOID);

    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll)
        return false;
    auto create = reinterpret_cast<PFN_RtlCreateQueryDebugBuffer>(
        reinterpret_cast<void *>(GetProcAddress(ntdll, "RtlCreateQueryDebugBuffer")));
    auto query = reinterpret_cast<PFN_RtlQueryProcessDebugInformation>(
        reinterpret_cast<void *>(GetProcAddress(ntdll, "RtlQueryProcessDebugInformation")));
    auto destroy = reinterpret_cast<PFN_RtlDestroyQueryDebugBuffer>(
        reinterpret_cast<void *>(GetProcAddress(ntdll, "RtlDestroyQueryDebugBuffer")));
    if (!create || !query || !destroy)
        return false;

    ULONG needed = 0;
    PVOID buffer = create(0, 0, &needed);
    if (!buffer)
        return false;
    ULONG allocSize = needed ? needed : (1u << 20);
    destroy(buffer);

    buffer = create(allocSize, 0, &needed);
    if (!buffer)
        return false;

    bool ok = false;
    const NTSTATUS st = query(pid, 0, buffer, allocSize);
    if (st == 0) {
        // RTL_QUERY_PROCESS_DEBUG_INFORMATION 头部:
        //   Reserved[2], ImageBaseName, ImagePathName, Committed, CommitSize, NumberOfHeaps
        const uint64_t *head = reinterpret_cast<const uint64_t *>(buffer);
        const uint64_t numberOfHeaps = head[6];
        if (numberOfHeaps > 0 && numberOfHeaps < 4096) {
            const uint64_t heapStride = 37;  // RTL_PROCESS_HEAP_INFORMATION 头部字段数
            const uint64_t segFields = 7;    // RTL_HEAP_SEGMENT 字段数
            const uint64_t pageSize = 4096;
            const uint64_t *base = head + 8;
            for (uint64_t h = 0; h < numberOfHeaps; ++h) {
                const uint64_t *hp = base + h * heapStride;
                const uint64_t heapBase = hp[1];
                if (heapBase < 0x10000 || heapBase > 0x00007FFFFFFFFFFFULL)
                    continue;
                const uint64_t *seg = hp + heapStride;
                const uint64_t segBytes =
                    static_cast<uint64_t>(reinterpret_cast<uintptr_t>(seg) - reinterpret_cast<uintptr_t>(head)) * 8;
                if (segBytes >= allocSize)
                    break;
                const uint64_t maxSegs = (allocSize - segBytes) / (segFields * 8);
                for (uint64_t s = 0; s < maxSegs; ++s) {
                    const uint64_t *sp = seg + s * segFields;
                    const uint64_t sig = sp[0];
                    const uint64_t ownerHeap = sp[1];
                    const uint64_t segAddr = sp[3];
                    const uint64_t numberOfPages = sp[4];
                    if (sig == 0)
                        break;
                    if (ownerHeap != heapBase)
                        continue;
                    if (segAddr < 0x10000 || segAddr > 0x00007FFFFFFFFFFFULL)
                        continue;
                    if (numberOfPages == 0 || numberOfPages > (1ull << 24))
                        break;
                    HeapSegment hs;
                    hs.base = segAddr;
                    hs.bytes = numberOfPages * pageSize;
                    out.push_back(hs);
                }
            }
            ok = !out.empty();
        }
    }
    destroy(buffer);
    return ok;
}

// ---------------------------------------------------------------------------
// 采集快照
// ---------------------------------------------------------------------------
Snapshot collectSnapshot(Target &target, bool includeFree)
{
    Snapshot s;
    s.pid = target.pid();
    s.time = nowIso();

    HANDLE h = target.handle();

    {
        wchar_t buf[MAX_PATH * 2];
        DWORD n = static_cast<DWORD>(sizeof(buf) / sizeof(buf[0]));
        if (QueryFullProcessImageNameW(h, 0, buf, &n)) {
            const std::wstring w(buf, n);
            s.exePath = narrow(w);
            const size_t slash = s.exePath.find_last_of("/\\");
            s.processName = (slash == std::string::npos) ? s.exePath : s.exePath.substr(slash + 1);
        }
    }

    PROCESS_MEMORY_COUNTERS_EX pmc;
    ZeroMemory(&pmc, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pmc), sizeof(pmc))) {
        s.workingSet = pmc.WorkingSetSize;
        s.peakWorkingSet = pmc.PeakWorkingSetSize;
        s.privateUsage = pmc.PrivateUsage;
        s.pagefileUsage = pmc.PagefileUsage;
    }
    DWORD handles = 0;
    if (GetProcessHandleCount(h, &handles))
        s.handleCount = handles;

    {
        HMODULE mods[2048];
        DWORD needed = 0;
        if (EnumProcessModulesEx(h, mods, sizeof(mods), &needed, LIST_MODULES_ALL)) {
            const DWORD count = needed / sizeof(HMODULE);
            for (DWORD i = 0; i < count; ++i) {
                MODULEINFO mi;
                ZeroMemory(&mi, sizeof(mi));
                if (!GetModuleInformation(h, mods[i], &mi, sizeof(mi)))
                    continue;
                ModuleInfo m;
                m.base = reinterpret_cast<uint64_t>(mi.lpBaseOfDll);
                m.size = mi.SizeOfImage;
                wchar_t path[MAX_PATH * 2];
                if (GetModuleFileNameExW(h, mods[i], path, MAX_PATH * 2)) {
                    const std::wstring w(path);
                    m.path = narrow(w);
                    const size_t slash = m.path.find_last_of("/\\");
                    if (slash != std::string::npos)
                        m.path = m.path.substr(slash + 1);
                }
                s.modules.push_back(m);
            }
        }
        s.moduleCount = s.modules.size();
    }

    {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            THREADENTRY32 te;
            ZeroMemory(&te, sizeof(te));
            te.dwSize = sizeof(te);
            if (Thread32First(snap, &te)) {
                do {
                    if (te.th32OwnerProcessID == s.pid)
                        ++s.threadCount;
                } while (Thread32Next(snap, &te));
            }
            CloseHandle(snap);
        }
    }

    std::vector<WsRun> wsRuns;
    uint64_t residentTotal = 0;
    const bool haveWs = collectWorkingSetRuns(h, wsRuns, residentTotal);
    s.residentTotal = residentTotal;

    std::vector<uint64_t> stackPointers = collectStackPointers(h);

    std::vector<HeapSegment> heapSegments;
    const bool haveHeaps = collectRemoteHeapSegments(s.pid, heapSegments);

    MEMORY_BASIC_INFORMATION mbi;
    ZeroMemory(&mbi, sizeof(mbi));
    uint64_t address = 0;
    size_t wsIdx = 0;
    while (VirtualQueryEx(h, reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(address)),
                           &mbi, sizeof(mbi)) == sizeof(mbi)) {
        const uint64_t base = reinterpret_cast<uint64_t>(mbi.BaseAddress);
        const uint64_t size = mbi.RegionSize;
        const uint64_t next = base + size;

        if (mbi.State == MEM_FREE && !includeFree) {
            address = next;
            continue;
        }

        Region r;
        r.base = base;
        r.size = size;
        r.state = mbi.State;
        r.type = mbi.Type;
        r.protect = mbi.Protect;

        if (mbi.Type == MEM_IMAGE)
            r.category = "Image";
        else if (mbi.Type == MEM_MAPPED) {
            wchar_t path[MAX_PATH * 2];
            if (GetMappedFileNameW(h, reinterpret_cast<LPVOID>(static_cast<uintptr_t>(base)),
                                   path, MAX_PATH * 2)) {
                const std::wstring w(path);
                r.file = narrow(w);
                const size_t slash = r.file.find_last_of("/\\");
                if (slash != std::string::npos)
                    r.file = r.file.substr(slash + 1);
                r.category = "Mapped File";
            } else {
                r.category = "Shared";
            }
        } else {
            const DWORD p = mbi.Protect & 0xFF;
            const bool exec = (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                                              PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
            const bool write = (mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY |
                                               PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
            if (exec && write)
                r.category = "Private RWX";
            else if (exec)
                r.category = "Private RX";
            else if (write)
                r.category = "Private RW";
            else if (p == PAGE_WRITECOPY)
                r.category = "Private WC";
            else
                r.category = "Private RO";
        }

        if (mbi.State == MEM_RESERVE)
            r.category += " (reserved)";

        if (mbi.Type == MEM_IMAGE) {
            for (const ModuleInfo &m : s.modules) {
                if (base >= m.base && base < m.base + m.size) {
                    r.module = m.path;
                    break;
                }
            }
        }

        if (haveHeaps && mbi.State == MEM_COMMIT) {
            for (const HeapSegment &hs : heapSegments) {
                if (base >= hs.base && base < hs.base + hs.bytes) {
                    r.category = "Heap";
                    break;
                }
            }
        }

        for (uint64_t sp : stackPointers) {
            if (sp >= base && sp < base + size) {
                r.stack = true;
                if (r.category.compare(0, 6, "Private") == 0)
                    r.category = "Thread Stack";
                break;
            }
        }

        if (haveWs) {
            // 工作集条目 = 单个驻留页, 按地址归并到 VAD
            while (wsIdx < wsRuns.size() && wsRuns[wsIdx].address < base + size) {
                const uint64_t addr = wsRuns[wsIdx].address;
                if (addr >= base)
                    r.resident += 4096;
                ++wsIdx;
            }
        }

        s.regions.push_back(r);
        ++s.regionCount;
        if (mbi.State != MEM_FREE)
            s.virtualTotal += size;
        if (mbi.State == MEM_COMMIT) {
            s.committed += size;
            if (mbi.Type == MEM_PRIVATE)
                s.privateCommit += size;
            else if (mbi.Type == MEM_IMAGE)
                s.imageCommit += size;
            else if (mbi.Type == MEM_MAPPED)
                s.mappedCommit += size;
        } else if (mbi.State == MEM_RESERVE) {
            s.reserved += size;
        }

        CategoryStat &cs = s.categories[r.category];
        ++cs.regions;
        if (mbi.State == MEM_COMMIT)
            cs.committed += size;
        else if (mbi.State == MEM_RESERVE)
            cs.reserved += size;
        cs.resident += r.resident;

        if (next <= address)
            break;
        address = next;
    }
    return s;
}

// ---------------------------------------------------------------------------
// JSON 输出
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

void writeSnapshotJson(const Snapshot &s, const std::string &path)
{
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        std::cerr << "无法写入 " << path << "\n";
        return;
    }
    out << "{\n";
    out << "  \"schema\": " << jsonEscape(s.schema) << ",\n";
    out << "  \"time\": " << jsonEscape(s.time) << ",\n";
    out << "  \"pid\": " << s.pid << ",\n";
    out << "  \"process\": " << jsonEscape(s.processName) << ",\n";
    out << "  \"exe\": " << jsonEscape(s.exePath) << ",\n";
    out << "  \"totals\": {\n";
    out << "    \"workingSet\": " << s.workingSet << ",\n";
    out << "    \"peakWorkingSet\": " << s.peakWorkingSet << ",\n";
    out << "    \"privateUsage\": " << s.privateUsage << ",\n";
    out << "    \"pagefileUsage\": " << s.pagefileUsage << ",\n";
    out << "    \"virtualTotal\": " << s.virtualTotal << ",\n";
    out << "    \"committed\": " << s.committed << ",\n";
    out << "    \"reserved\": " << s.reserved << ",\n";
    out << "    \"privateCommit\": " << s.privateCommit << ",\n";
    out << "    \"imageCommit\": " << s.imageCommit << ",\n";
    out << "    \"mappedCommit\": " << s.mappedCommit << ",\n";
    out << "    \"resident\": " << s.residentTotal << ",\n";
    out << "    \"regionCount\": " << s.regionCount << ",\n";
    out << "    \"moduleCount\": " << s.moduleCount << ",\n";
    out << "    \"handleCount\": " << s.handleCount << ",\n";
    out << "    \"threadCount\": " << s.threadCount << "\n";
    out << "  },\n";

    out << "  \"categories\": {\n";
    bool first = true;
    for (const auto &kv : s.categories) {
        if (!first)
            out << ",\n";
        first = false;
        out << "    " << jsonEscape(kv.first) << ": {"
            << "\"regions\": " << kv.second.regions
            << ", \"committed\": " << kv.second.committed
            << ", \"reserved\": " << kv.second.reserved
            << ", \"resident\": " << kv.second.resident << "}";
    }
    out << "\n  },\n";

    out << "  \"modules\": [\n";
    for (size_t i = 0; i < s.modules.size(); ++i) {
        const ModuleInfo &m = s.modules[i];
        out << "    {\"base\": " << m.base << ", \"size\": " << m.size
            << ", \"path\": " << jsonEscape(m.path) << "}";
        if (i + 1 < s.modules.size())
            out << ",";
        out << "\n";
    }
    out << "  ],\n";

    out << "  \"regions\": [\n";
    for (size_t i = 0; i < s.regions.size(); ++i) {
        const Region &r = s.regions[i];
        out << "    {\"base\": " << r.base << ", \"size\": " << r.size
            << ", \"state\": " << jsonEscape(stateName(r.state))
            << ", \"type\": " << jsonEscape(typeName(r.type))
            << ", \"protect\": " << jsonEscape(protectName(r.protect))
            << ", \"category\": " << jsonEscape(r.category)
            << ", \"resident\": " << r.resident
            << ", \"stack\": " << (r.stack ? "true" : "false")
            << ", \"module\": " << jsonEscape(r.module)
            << ", \"file\": " << jsonEscape(r.file) << "}";
        if (i + 1 < s.regions.size())
            out << ",";
        out << "\n";
    }
    out << "  ]\n";
    out << "}\n";
}

// ---------------------------------------------------------------------------
// 极简 JSON 解析 (只够读本工具自己的快照)
// ---------------------------------------------------------------------------
struct JValue
{
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<JValue> arr;
    std::vector<std::pair<std::string, JValue>> obj;

    const JValue *find(const std::string &key) const
    {
        for (const auto &kv : obj)
            if (kv.first == key)
                return &kv.second;
        return nullptr;
    }
    uint64_t u64() const { return static_cast<uint64_t>(num); }
};

class JsonParser
{
public:
    explicit JsonParser(const std::string &text) : m_text(text) {}

    bool parse(JValue &out)
    {
        skipWs();
        return parseValue(out);
    }

private:
    const std::string &m_text;
    size_t m_pos = 0;

    void skipWs()
    {
        while (m_pos < m_text.size() &&
               (m_text[m_pos] == ' ' || m_text[m_pos] == '\t' ||
                m_text[m_pos] == '\n' || m_text[m_pos] == '\r'))
            ++m_pos;
    }

    bool parseValue(JValue &out)
    {
        skipWs();
        if (m_pos >= m_text.size())
            return false;
        const char c = m_text[m_pos];
        if (c == '{')
            return parseObject(out);
        if (c == '[')
            return parseArray(out);
        if (c == '"') {
            out.type = JValue::Str;
            return parseString(out.str);
        }
        if (c == 't' || c == 'f') {
            out.type = JValue::Bool;
            if (m_text.compare(m_pos, 4, "true") == 0) {
                out.b = true;
                m_pos += 4;
                return true;
            }
            if (m_text.compare(m_pos, 5, "false") == 0) {
                out.b = false;
                m_pos += 5;
                return true;
            }
            return false;
        }
        if (c == 'n') {
            if (m_text.compare(m_pos, 4, "null") == 0) {
                out.type = JValue::Null;
                m_pos += 4;
                return true;
            }
            return false;
        }
        size_t start = m_pos;
        while (m_pos < m_text.size() &&
               (std::isdigit(static_cast<unsigned char>(m_text[m_pos])) || m_text[m_pos] == '-' ||
                m_text[m_pos] == '+' || m_text[m_pos] == '.' || m_text[m_pos] == 'e' ||
                m_text[m_pos] == 'E'))
            ++m_pos;
        if (m_pos == start)
            return false;
        out.type = JValue::Num;
        out.num = std::strtod(m_text.substr(start, m_pos - start).c_str(), nullptr);
        return true;
    }

    bool parseObject(JValue &out)
    {
        out.type = JValue::Obj;
        ++m_pos; // {
        skipWs();
        if (m_pos < m_text.size() && m_text[m_pos] == '}') {
            ++m_pos;
            return true;
        }
        while (true) {
            skipWs();
            std::string key;
            if (m_pos >= m_text.size() || m_text[m_pos] != '"')
                return false;
            if (!parseString(key))
                return false;
            skipWs();
            if (m_pos >= m_text.size() || m_text[m_pos] != ':')
                return false;
            ++m_pos;
            JValue value;
            if (!parseValue(value))
                return false;
            out.obj.emplace_back(key, std::move(value));
            skipWs();
            if (m_pos < m_text.size() && m_text[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_pos < m_text.size() && m_text[m_pos] == '}') {
                ++m_pos;
                return true;
            }
            return false;
        }
    }

    bool parseArray(JValue &out)
    {
        out.type = JValue::Arr;
        ++m_pos; // [
        skipWs();
        if (m_pos < m_text.size() && m_text[m_pos] == ']') {
            ++m_pos;
            return true;
        }
        while (true) {
            JValue value;
            if (!parseValue(value))
                return false;
            out.arr.push_back(std::move(value));
            skipWs();
            if (m_pos < m_text.size() && m_text[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_pos < m_text.size() && m_text[m_pos] == ']') {
                ++m_pos;
                return true;
            }
            return false;
        }
    }

    bool parseString(std::string &out)
    {
        out.clear();
        ++m_pos; // 开引号
        while (m_pos < m_text.size()) {
            const char c = m_text[m_pos++];
            if (c == '"')
                return true;
            if (c == '\\') {
                if (m_pos >= m_text.size())
                    return false;
                const char e = m_text[m_pos++];
                switch (e) {
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case '"': out += '"';  break;
                case '\\': out += '\\'; break;
                case '/': out += '/';  break;
                case 'u': {
                    if (m_pos + 4 > m_text.size())
                        return false;
                    const std::string hexPart = m_text.substr(m_pos, 4);
                    m_pos += 4;
                    const long code = std::strtol(hexPart.c_str(), nullptr, 16);
                    if (code < 0x80) {
                        out += static_cast<char>(code);
                    } else if (code < 0x800) {
                        out += static_cast<char>(0xC0 | (code >> 6));
                        out += static_cast<char>(0x80 | (code & 0x3F));
                    } else {
                        out += static_cast<char>(0xE0 | (code >> 12));
                        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                        out += static_cast<char>(0x80 | (code & 0x3F));
                    }
                    break;
                }
                default: out += e; break;
                }
            } else {
                out += c;
            }
        }
        return false;
    }
};

bool readSnapshotFile(const std::string &path, Snapshot &out)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    JValue root;
    JsonParser parser(text);
    if (!parser.parse(root) || root.type != JValue::Obj)
        return false;
    if (const JValue *v = root.find("schema"))  out.schema = v->str;
    if (const JValue *v = root.find("time"))    out.time = v->str;
    if (const JValue *v = root.find("pid"))     out.pid = static_cast<uint32_t>(v->u64());
    if (const JValue *v = root.find("process")) out.processName = v->str;
    if (const JValue *v = root.find("exe"))     out.exePath = v->str;
    if (const JValue *t = root.find("totals")) {
        auto grab = [&](const char *k, uint64_t &dst) {
            if (const JValue *v = t->find(k))
                dst = v->u64();
        };
        grab("workingSet", out.workingSet);
        grab("peakWorkingSet", out.peakWorkingSet);
        grab("privateUsage", out.privateUsage);
        grab("pagefileUsage", out.pagefileUsage);
        grab("virtualTotal", out.virtualTotal);
        grab("committed", out.committed);
        grab("reserved", out.reserved);
        grab("privateCommit", out.privateCommit);
        grab("imageCommit", out.imageCommit);
        grab("mappedCommit", out.mappedCommit);
        grab("resident", out.residentTotal);
        grab("regionCount", out.regionCount);
        grab("moduleCount", out.moduleCount);
        grab("handleCount", out.handleCount);
        grab("threadCount", out.threadCount);
    }
    if (const JValue *cats = root.find("categories")) {
        for (const auto &kv : cats->obj) {
            CategoryStat cs;
            if (const JValue *v = kv.second.find("regions"))   cs.regions = v->u64();
            if (const JValue *v = kv.second.find("committed")) cs.committed = v->u64();
            if (const JValue *v = kv.second.find("reserved"))  cs.reserved = v->u64();
            if (const JValue *v = kv.second.find("resident"))  cs.resident = v->u64();
            out.categories[kv.first] = cs;
        }
    }
    if (const JValue *mods = root.find("modules")) {
        for (const JValue &m : mods->arr) {
            ModuleInfo mi;
            if (const JValue *v = m.find("base")) mi.base = v->u64();
            if (const JValue *v = m.find("size")) mi.size = v->u64();
            if (const JValue *v = m.find("path")) mi.path = v->str;
            out.modules.push_back(mi);
        }
    }
    if (const JValue *regs = root.find("regions")) {
        for (const JValue &r : regs->arr) {
            Region rg;
            if (const JValue *v = r.find("base"))     rg.base = v->u64();
            if (const JValue *v = r.find("size"))     rg.size = v->u64();
            if (const JValue *v = r.find("state"))
                rg.state = (v->str == "MEM_COMMIT") ? MEM_COMMIT
                        : (v->str == "MEM_RESERVE" ? MEM_RESERVE : MEM_FREE);
            if (const JValue *v = r.find("type"))
                rg.type = (v->str == "MEM_PRIVATE") ? MEM_PRIVATE
                        : (v->str == "MEM_IMAGE" ? MEM_IMAGE : MEM_MAPPED);
            if (const JValue *v = r.find("category")) rg.category = v->str;
            if (const JValue *v = r.find("resident")) rg.resident = v->u64();
            if (const JValue *v = r.find("stack"))    rg.stack = v->b;
            if (const JValue *v = r.find("module"))   rg.module = v->str;
            if (const JValue *v = r.find("file"))     rg.file = v->str;
            out.regions.push_back(rg);
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// 文本报告
// ---------------------------------------------------------------------------
void writeSnapshotText(const Snapshot &s, const std::string &path, int topN)
{
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        std::cerr << "无法写入 " << path << "\n";
        return;
    }
    out << "==== memvad 快照 ====\n";
    out << "进程: " << s.processName << " (PID " << s.pid << ")\n";
    out << "路径: " << s.exePath << "\n";
    out << "时间: " << s.time << "\n\n";

    out << "---- 总量 ----\n";
    out << "提交大小 PrivateUsage : " << humanBytes(s.privateUsage) << "\n";
    out << "已提交 (VAD 统计)     : " << humanBytes(s.committed) << "\n";
    out << "  私有 MEM_PRIVATE    : " << humanBytes(s.privateCommit) << "\n";
    out << "  映像 MEM_IMAGE      : " << humanBytes(s.imageCommit) << "\n";
    out << "  映射 MEM_MAPPED     : " << humanBytes(s.mappedCommit) << "\n";
    out << "保留 (MEM_RESERVE)    : " << humanBytes(s.reserved) << "\n";
    out << "虚拟地址空间          : " << humanBytes(s.virtualTotal) << "\n";
    out << "工作集                : " << humanBytes(s.workingSet) << "\n";
    out << "驻留页合计            : " << humanBytes(s.residentTotal) << "\n";
    out << "句柄 / 线程 / 模块    : " << s.handleCount << " / " << s.threadCount
        << " / " << s.moduleCount << "\n";
    out << "区域数                : " << s.regionCount << "\n\n";

    out << "---- 分类汇总 ----\n";
    out << "类别                       区域数        提交量         驻留\n";
    std::vector<std::pair<std::string, CategoryStat>> cats(s.categories.begin(), s.categories.end());
    std::sort(cats.begin(), cats.end(),
              [](const std::pair<std::string, CategoryStat> &a,
                 const std::pair<std::string, CategoryStat> &b) {
                  return a.second.committed > b.second.committed;
              });
    for (const auto &kv : cats) {
        char line[256];
        std::snprintf(line, sizeof(line), "%-26s %8llu  %12s  %12s\n",
                      kv.first.c_str(),
                      static_cast<unsigned long long>(kv.second.regions),
                      humanBytes(kv.second.committed).c_str(),
                      humanBytes(kv.second.resident).c_str());
        out << line;
    }
    out << "\n";

    std::vector<const Region *> regions;
    regions.reserve(s.regions.size());
    for (const Region &r : s.regions)
        regions.push_back(&r);
    std::sort(regions.begin(), regions.end(),
              [](const Region *a, const Region *b) { return a->size > b->size; });
    out << "---- TOP " << topN << " 区域 (按大小) ----\n";
    out << "基址                 大小         驻留         类别                 保护  归属\n";
    for (size_t i = 0; i < regions.size() && static_cast<int>(i) < topN; ++i) {
        const Region *r = regions[i];
        char line[512];
        std::snprintf(line, sizeof(line), "%-20s %10s %12s  %-20s %-5s %s\n",
                      hex(r->base).c_str(),
                      humanBytes(r->size).c_str(),
                      humanBytes(r->resident).c_str(),
                      r->category.c_str(),
                      protectName(r->protect),
                      r->module.empty() ? r->file.c_str() : r->module.c_str());
        out << line;
    }
    out << "\n";
}

// ---------------------------------------------------------------------------
// 差分
// ---------------------------------------------------------------------------
void diffSnapshots(const Snapshot &a, const Snapshot &b)
{
    std::cout << "==== memvad 差分 ====\n";
    std::cout << "A: " << a.time << "  " << a.processName << " (PID " << a.pid << ")\n";
    std::cout << "B: " << b.time << "  " << b.processName << " (PID " << b.pid << ")\n\n";

    auto delta = [](uint64_t x, uint64_t y) {
        const int64_t d = static_cast<int64_t>(y) - static_cast<int64_t>(x);
        return std::string(d >= 0 ? "+" : "-") +
               humanBytes(static_cast<uint64_t>(d < 0 ? -d : d));
    };

    std::cout << "---- 总量变化 ----\n";
    std::cout << "提交大小 PrivateUsage : " << delta(a.privateUsage, b.privateUsage) << "\n";
    std::cout << "已提交 (VAD)          : " << delta(a.committed, b.committed) << "\n";
    std::cout << "  私有                : " << delta(a.privateCommit, b.privateCommit) << "\n";
    std::cout << "  映像                : " << delta(a.imageCommit, b.imageCommit) << "\n";
    std::cout << "  映射文件            : " << delta(a.mappedCommit, b.mappedCommit) << "\n";
    std::cout << "保留                  : " << delta(a.reserved, b.reserved) << "\n";
    std::cout << "虚拟地址空间          : " << delta(a.virtualTotal, b.virtualTotal) << "\n";
    std::cout << "工作集                : " << delta(a.workingSet, b.workingSet) << "\n";
    std::cout << "驻留页                : " << delta(a.residentTotal, b.residentTotal) << "\n";
    std::cout << "句柄 / 线程           : " << delta(a.handleCount, b.handleCount) << " / "
              << delta(a.threadCount, b.threadCount) << "\n\n";

    std::cout << "---- 分类变化 ----\n";
    std::set<std::string> names;
    for (const auto &kv : a.categories)
        names.insert(kv.first);
    for (const auto &kv : b.categories)
        names.insert(kv.first);
    for (const std::string &name : names) {
        CategoryStat ca, cb;
        auto ia = a.categories.find(name);
        auto ib = b.categories.find(name);
        if (ia != a.categories.end())
            ca = ia->second;
        if (ib != b.categories.end())
            cb = ib->second;
        const int64_t dc = static_cast<int64_t>(cb.committed) - static_cast<int64_t>(ca.committed);
        const int64_t dr = static_cast<int64_t>(cb.resident) - static_cast<int64_t>(ca.resident);
        if (!dc && !dr)
            continue;
        std::cout << name << ": 提交 " << (dc >= 0 ? "+" : "-")
                  << humanBytes(static_cast<uint64_t>(dc < 0 ? -dc : dc))
                  << ", 驻留 " << (dr >= 0 ? "+" : "-")
                  << humanBytes(static_cast<uint64_t>(dr < 0 ? -dr : dr)) << "\n";
    }
    std::cout << "\n";

    std::map<uint64_t, const Region *> mapA, mapB;
    for (const Region &r : a.regions)
        mapA[r.base] = &r;
    for (const Region &r : b.regions)
        mapB[r.base] = &r;

    std::vector<std::pair<int64_t, const Region *>> grown;
    std::vector<std::pair<int64_t, const Region *>> shrunk;
    for (const auto &kv : mapB) {
        auto it = mapA.find(kv.first);
        if (it == mapA.end())
            continue;
        const int64_t d = static_cast<int64_t>(kv.second->size) - static_cast<int64_t>(it->second->size);
        if (d > 0)
            grown.emplace_back(d, kv.second);
        else if (d < 0)
            shrunk.emplace_back(d, kv.second);
    }
    std::sort(grown.begin(), grown.end(),
              [](const std::pair<int64_t, const Region *> &x, const std::pair<int64_t, const Region *> &y) {
                  return x.first > y.first;
              });
    std::sort(shrunk.begin(), shrunk.end(),
              [](const std::pair<int64_t, const Region *> &x, const std::pair<int64_t, const Region *> &y) {
                  return x.first < y.first;
              });

    if (!grown.empty()) {
        std::cout << "---- 同一基址变大的区域 ----\n";
        for (size_t i = 0; i < grown.size() && i < 20; ++i) {
            const Region *r = grown[i].second;
            std::cout << hex(r->base) << "  +" << humanBytes(static_cast<uint64_t>(grown[i].first))
                      << "  -> " << humanBytes(r->size) << "  [" << r->category << "]"
                      << (r->module.empty() ? "" : " " + r->module) << "\n";
        }
        std::cout << "\n";
    }
    if (!shrunk.empty()) {
        std::cout << "---- 同一基址变小的区域 ----\n";
        for (size_t i = 0; i < shrunk.size() && i < 10; ++i) {
            const Region *r = shrunk[i].second;
            std::cout << hex(r->base) << "  " << humanBytes(static_cast<uint64_t>(-shrunk[i].first))
                      << "  -> " << humanBytes(r->size) << "  [" << r->category << "]\n";
        }
        std::cout << "\n";
    }

    std::vector<const Region *> fresh;
    for (const auto &kv : mapB) {
        if (mapA.find(kv.first) == mapA.end() && kv.second->state == MEM_COMMIT)
            fresh.push_back(kv.second);
    }
    std::sort(fresh.begin(), fresh.end(),
              [](const Region *x, const Region *y) { return x->size > y->size; });
    if (!fresh.empty()) {
        std::cout << "---- B 中新出现的已提交区域 (地址可能因分配器行为平移) ----\n";
        for (size_t i = 0; i < fresh.size() && i < 20; ++i) {
            const Region *r = fresh[i];
            std::cout << hex(r->base) << "  " << humanBytes(r->size) << "  [" << r->category << "]"
                      << "  驻留 " << humanBytes(r->resident)
                      << (r->module.empty() ? "" : "  " + r->module) << "\n";
        }
        std::cout << "\n";
    }
}

// ---------------------------------------------------------------------------
// 命令行
// ---------------------------------------------------------------------------
void usage()
{
    std::cout <<
        "memvad —— Windows 用户态 VAD 快照 / 差分 / 守望工具\n\n"
        "用法:\n"
        "  memvad [--pid <PID> | --name <exe.exe> | --self] [选项]\n"
        "  memvad --diff <A.json> <B.json>\n\n"
        "目标:\n"
        "  --pid <PID>        附加到指定进程 (同用户即可, 不需要管理员)\n"
        "  --name <exe.exe>   按可执行文件名查找进程\n"
        "  --self             快照自己 (默认)\n\n"
        "输出:\n"
        "  --json <file>      写出 JSON 快照\n"
        "  --text <file>      写出文本报告\n"
        "  --top <N>          文本报告里列出前 N 大区域 (默认 20)\n"
        "  --include-free     连 MEM_FREE 区域一起统计\n\n"
        "守望:\n"
        "  --watch <N>            连续采 N 次快照\n"
        "  --interval-ms <ms>     采样间隔 (默认 1000)\n"
        "  --stop-on-growth <MB>  提交量较基线增长超过该值就停止并落盘\n\n"
        "差分:\n"
        "  --diff <A.json> <B.json>   比较两份快照\n\n"
        "示例:\n"
        "  memvad --self --json s1.json --text s1.txt\n"
        "  memvad --pid 1234 --json s2.json --text s2.txt\n"
        "  memvad --diff s1.json s2.json\n";
}

} // namespace

int main(int argc, char **argv)
{
    SetConsoleOutputCP(CP_UTF8);

    std::string targetPidStr, targetName, jsonPath, textPath, diffA, diffB;
    bool self = true;
    int topN = 20;
    int watchCount = 1;
    int intervalMs = 1000;
    bool includeFree = false;
    long stopOnGrowthMb = -1;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](const char *what) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "缺少 " << what << " 的参数\n";
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--pid") { targetPidStr = next("--pid"); self = false; }
        else if (a == "--name") { targetName = next("--name"); self = false; }
        else if (a == "--self") { self = true; }
        else if (a == "--json") { jsonPath = next("--json"); }
        else if (a == "--text") { textPath = next("--text"); }
        else if (a == "--top") { topN = std::atoi(next("--top").c_str()); }
        else if (a == "--include-free") { includeFree = true; }
        else if (a == "--watch") { watchCount = std::atoi(next("--watch").c_str()); }
        else if (a == "--interval-ms") { intervalMs = std::atoi(next("--interval-ms").c_str()); }
        else if (a == "--stop-on-growth") { stopOnGrowthMb = std::atol(next("--stop-on-growth").c_str()); }
        else if (a == "--diff") {
            diffA = next("--diff A");
            diffB = next("--diff B");
        }
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else {
            std::cerr << "未知参数: " << a << "\n";
            usage();
            return 2;
        }
    }

    if (!diffA.empty() && !diffB.empty()) {
        Snapshot a, b;
        if (!readSnapshotFile(diffA, a)) {
            std::cerr << "无法读取 " << diffA << "\n";
            return 1;
        }
        if (!readSnapshotFile(diffB, b)) {
            std::cerr << "无法读取 " << diffB << "\n";
            return 1;
        }
        diffSnapshots(a, b);
        return 0;
    }

    Target target;
    if (self) {
        target.attachSelf();
    } else if (!targetPidStr.empty()) {
        if (!target.attachPid(static_cast<uint32_t>(std::strtoul(targetPidStr.c_str(), nullptr, 10)))) {
            std::cerr << "无法附加 PID " << targetPidStr << " (错误 " << GetLastError()
                      << "): 需要 PROCESS_QUERY_INFORMATION|PROCESS_VM_READ 权限\n";
            return 1;
        }
    } else if (!targetName.empty()) {
        if (!target.attachByName(targetName)) {
            std::cerr << "找不到进程 " << targetName << "\n";
            return 1;
        }
    }

    std::vector<Snapshot> snaps;
    uint64_t baseCommit = 0;
    for (int round = 0; round < watchCount; ++round) {
        Snapshot s = collectSnapshot(target, includeFree);
        if (round == 0)
            baseCommit = s.privateUsage;
        snaps.push_back(s);

        std::cout << "[" << s.time << "] PID " << s.pid << " " << s.processName
                  << " 提交 " << humanBytes(s.privateUsage)
                  << " 已提交 " << humanBytes(s.committed)
                  << " 私有 " << humanBytes(s.privateCommit)
                  << " 保留 " << humanBytes(s.reserved)
                  << " 工作集 " << humanBytes(s.workingSet)
                  << " 区域 " << s.regionCount << "\n";

        if (stopOnGrowthMb >= 0 && round > 0) {
            const int64_t growth = static_cast<int64_t>(s.privateUsage) - static_cast<int64_t>(baseCommit);
            if (growth >= static_cast<int64_t>(stopOnGrowthMb) * 1024 * 1024) {
                std::cout << "提交量较基线增长 " << humanBytes(static_cast<uint64_t>(growth))
                          << ", 达到阈值, 停止守望\n";
                break;
            }
        }
        if (round + 1 < watchCount)
            Sleep(static_cast<DWORD>(intervalMs));
    }

    if (!jsonPath.empty()) {
        writeSnapshotJson(snaps.front(), jsonPath);
        if (snaps.size() > 1) {
            const std::string stem = jsonPath.substr(0, jsonPath.find_last_of('.'));
            const std::string ext = jsonPath.substr(jsonPath.find_last_of('.'));
            for (size_t i = 0; i < snaps.size(); ++i) {
                char suffix[32];
                std::snprintf(suffix, sizeof(suffix), "_%02zu", i);
                writeSnapshotJson(snaps[i], stem + suffix + ext);
            }
            std::cout << "已写出 " << snaps.size() << " 份快照 (" << stem << "_NN" << ext << ")\n";
        }
        std::cout << "JSON: " << jsonPath << "\n";
    }
    if (!textPath.empty()) {
        writeSnapshotText(snaps.front(), textPath, topN);
        std::cout << "文本报告: " << textPath << "\n";
    }

    if (snaps.size() > 1) {
        std::cout << "\n";
        diffSnapshots(snaps.front(), snaps.back());
    }
    return 0;
}
