// memtrack_inject —— 把 MemTrack.dll 注入运行中的进程
//
//   memtrack_inject <pid> [dll路径]      注入并开始记录
//   memtrack_inject <pid> --stop         调用 MemTrackStop (落盘报告) 并退出
//
// 实现要点:
//   * Windows 上每个进程的 kernel32 基址不同 (ASLR), 所以 LoadLibraryW 的目标
//     地址要用 "目标进程的 kernel32 基址 + 本进程 LoadLibraryW 的 RVA" 算出来。
//   * 需要 PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
//     PROCESS_QUERY_INFORMATION; 同用户的进程通常不需要管理员权限。
//
// 注意: 输出全部用 ASCII, 避免控制台代码页导致的乱码。

#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {

std::wstring widenArg(const char *s)
{
    if (!s || !*s)
        return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 0)
        return std::wstring();
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    return out;
}

uintptr_t remoteModuleBase(DWORD pid, const wchar_t *name)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    MODULEENTRY32W me;
    ZeroMemory(&me, sizeof(me));
    me.dwSize = sizeof(me);
    uintptr_t base = 0;
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, name) == 0) {
                base = reinterpret_cast<uintptr_t>(me.modBaseAddr);
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return base;
}

// 取目标进程里某个导出函数的地址 (用 RVA 换算, 规避 ASLR)
// localPath 非空时, 直接从文件解析导出表 —— 目标 DLL 只存在于目标进程,
// 我们自己进程里并没有加载它, 不能靠 GetModuleHandle 拿基址。
// 取目标进程里某个导出函数的地址 (用 RVA 换算, 规避 ASLR)
// localPath 非空时, 直接从文件解析导出表 —— 目标 DLL 只存在于目标进程,
// 我们自己进程里并没有加载它, 不能靠 GetModuleHandle 拿基址。
//
// 这里不用 LoadLibraryEx/GetProcAddress: DONT_RESOLVE_DLL_REFERENCES 与
// LOAD_LIBRARY_AS_DATAFILE 组合在本机实测会直接映射失败, 拿不到导出地址。
// 改为直接解析 PE 的 IMAGE_DIRECTORY_ENTRY_EXPORT, 自己算函数 RVA。
uintptr_t exportRvaFromFile(const std::wstring &dllPath, const char *procName)
{
    HANDLE hFile = CreateFileW(dllPath.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE)
        return 0;

    LARGE_INTEGER li;
    li.QuadPart = 0;
    if (!GetFileSizeEx(hFile, &li) || li.QuadPart <= 0) {
        CloseHandle(hFile);
        return 0;
    }
    const SIZE_T size = static_cast<SIZE_T>(li.QuadPart);
    HANDLE hMap = CreateFileMappingW(hFile, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!hMap) {
        CloseHandle(hFile);
        return 0;
    }
    const unsigned char *base = static_cast<const unsigned char *>(
        MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0));
    if (!base) {
        CloseHandle(hMap);
        CloseHandle(hFile);
        return 0;
    }

    uintptr_t rva = 0;
    do {
        if (size < sizeof(IMAGE_DOS_HEADER))
            break;
        const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0)
            break;
        const DWORD peOff = static_cast<DWORD>(dos->e_lfanew);
        if (static_cast<SIZE_T>(peOff) + sizeof(IMAGE_NT_HEADERS64) > size)
            break;
        const IMAGE_NT_HEADERS64 *nt =
            reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + peOff);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            break;
        if (nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
            break;

        // 节表: 紧跟在 NT 头之后
        const IMAGE_SECTION_HEADER *sections = reinterpret_cast<const IMAGE_SECTION_HEADER *>(
            base + peOff + sizeof(IMAGE_NT_HEADERS64));

        // RVA -> 文件偏移。PE 里 DataDirectory 和导出表里存的全是 RVA,
        // 只有节表里才给 PointerToRawData, 必须换算后才能直接索引文件字节。
        auto rvaToOff = [&](DWORD rvaIn, SIZE_T &off) -> bool {
            if (rvaIn < nt->OptionalHeader.SizeOfHeaders) {
                off = rvaIn;
                return off < size;
            }
            for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
                const IMAGE_SECTION_HEADER &s = sections[i];
                const DWORD vsize = s.Misc.VirtualSize ? s.Misc.VirtualSize : s.SizeOfRawData;
                if (rvaIn >= s.VirtualAddress && rvaIn < s.VirtualAddress + vsize) {
                    off = static_cast<SIZE_T>(s.PointerToRawData) + (rvaIn - s.VirtualAddress);
                    return off < size;
                }
            }
            return false;
        };

        const IMAGE_DATA_DIRECTORY &dir =
            nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
        if (!dir.VirtualAddress || !dir.Size)
            break;

        SIZE_T expOff = 0;
        if (!rvaToOff(dir.VirtualAddress, expOff))
            break;
        if (expOff + sizeof(IMAGE_EXPORT_DIRECTORY) > size)
            break;

        const IMAGE_EXPORT_DIRECTORY *exp =
            reinterpret_cast<const IMAGE_EXPORT_DIRECTORY *>(base + expOff);

        SIZE_T namesOff = 0, ordsOff = 0, funcsOff = 0;
        if (!rvaToOff(exp->AddressOfNames, namesOff) ||
            !rvaToOff(exp->AddressOfNameOrdinals, ordsOff) ||
            !rvaToOff(exp->AddressOfFunctions, funcsOff))
            break;
        if (namesOff + sizeof(DWORD) * static_cast<SIZE_T>(exp->NumberOfNames) > size)
            break;
        if (ordsOff + sizeof(WORD) * static_cast<SIZE_T>(exp->NumberOfNames) > size)
            break;
        if (funcsOff + sizeof(DWORD) * static_cast<SIZE_T>(exp->NumberOfFunctions) > size)
            break;

        const size_t nameLen = strlen(procName);
        for (DWORD i = 0; i < exp->NumberOfNames; ++i) {
            const DWORD nameRva =
                *reinterpret_cast<const DWORD *>(base + namesOff + sizeof(DWORD) * i);
            SIZE_T nameOff = 0;
            if (!rvaToOff(nameRva, nameOff))
                continue;
            const char *cand = reinterpret_cast<const char *>(base + nameOff);
            if (strncmp(cand, procName, nameLen) != 0 || cand[nameLen] != '\0')
                continue;
            const WORD ordinalIndex =
                *reinterpret_cast<const WORD *>(base + ordsOff + sizeof(WORD) * i);
            if (ordinalIndex >= exp->NumberOfFunctions)
                break;
            const DWORD funcRva =
                *reinterpret_cast<const DWORD *>(base + funcsOff + sizeof(DWORD) * ordinalIndex);
            // 转发导出 (RVA 落在导出目录内) 不在本工具的使用场景, 直接跳过
            if (funcRva >= dir.VirtualAddress && funcRva < dir.VirtualAddress + dir.Size)
                break;
            rva = funcRva;
            break;
        }
    } while (false);

    UnmapViewOfFile(base);
    CloseHandle(hMap);
    CloseHandle(hFile);
    return rva;
}

uintptr_t remoteProc(DWORD pid, const wchar_t *moduleName, const char *procName,
                     const std::wstring &localPath = std::wstring())
{
    const uintptr_t moduleBase = remoteModuleBase(pid, moduleName);
    if (!moduleBase)
        return 0;
    uintptr_t rva = 0;
    if (!localPath.empty()) {
        rva = exportRvaFromFile(localPath, procName);
    } else {
        const HMODULE local = GetModuleHandleW(moduleName);
        if (!local)
            return 0;
        FARPROC localProc = GetProcAddress(local, procName);
        if (!localProc)
            return 0;
        rva = reinterpret_cast<uintptr_t>(localProc) - reinterpret_cast<uintptr_t>(local);
    }
    if (!rva)
        return 0;
    return moduleBase + rva;
}

bool writeRemote(HANDLE hProcess, void *remote, const void *data, size_t size)
{
    return WriteProcessMemory(hProcess, remote, data, size, nullptr) != 0;
}

bool callRemote(HANDLE hProcess, uintptr_t address, void *param, DWORD waitMs,
                 DWORD *exitCode = nullptr)
{
    HANDLE th = CreateRemoteThread(hProcess, nullptr, 0,
                                    reinterpret_cast<LPTHREAD_START_ROUTINE>(address), param, 0, nullptr);
    if (!th)
        return false;
    WaitForSingleObject(th, waitMs);
    if (exitCode) {
        DWORD code = 0;
        if (GetExitCodeThread(th, &code))
            *exitCode = code;
    }
    CloseHandle(th);
    return true;
}

// 列出目标进程已加载的模块, 便于排查注入失败
void dumpModules(DWORD pid)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) {
        printf("  (cannot snapshot modules, error %lu)\n", GetLastError());
        return;
    }
    MODULEENTRY32W me;
    ZeroMemory(&me, sizeof(me));
    me.dwSize = sizeof(me);
    int count = 0;
    if (Module32FirstW(snap, &me)) {
        do {
            if (wcsstr(me.szModule, L"Mem") || wcsstr(me.szModule, L"Track"))
                printf("  module: %ls  base=%p size=%lu\n", me.szModule,
                       (void *)me.modBaseAddr, (unsigned long)me.modBaseSize);
            ++count;
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    printf("  total modules: %d\n", count);
}

} // namespace

int main(int argc, char **argv)
{
    SetConsoleOutputCP(CP_UTF8);
    if (argc < 2) {
        printf("Usage: memtrack_inject <pid> [dll path]\n"
               "       memtrack_inject <pid> --stop\n");
        return 2;
    }
    const DWORD pid = static_cast<DWORD>(atoi(argv[1]));
    const bool stopOnly = (argc >= 3 && _stricmp(argv[2], "--stop") == 0);

    HANDLE hProcess = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION
                                   | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                                   FALSE, pid);
    if (!hProcess) {
        printf("Failed to open process %lu (error %lu)\n", pid, GetLastError());
        return 1;
    }

    if (stopOnly) {
        // 停止时也要从文件解析 RVA (本进程没有加载 MemTrack.dll)
        std::wstring stopDll = L"MemTrack.dll";
        {
            wchar_t self[MAX_PATH * 2];
            if (GetModuleFileNameW(nullptr, self, MAX_PATH * 2)) {
                std::wstring p(self);
                const size_t slash = p.find_last_of(L"\\/");
                if (slash != std::wstring::npos)
                    stopDll = p.substr(0, slash) + L"\\MemTrack.dll";
            }
        }
        const uintptr_t fn = remoteProc(pid, L"MemTrack.dll", "MemTrackStop", stopDll);
        if (!fn) {
            printf("MemTrack.dll is not loaded in target process; cannot stop\n");
            printf("  dll path: %ls\n", stopDll.c_str());
            printf("  rva parsed from file: 0x%lX\n",
                   (unsigned long)exportRvaFromFile(stopDll, "MemTrackStop"));
            printf("  module base in target: 0x%lX\n",
                   (unsigned long)remoteModuleBase(pid, L"MemTrack.dll"));
            CloseHandle(hProcess);
            return 1;
        }
        callRemote(hProcess, fn, nullptr, 8000);
        printf("Requested target to flush the report\n");
        CloseHandle(hProcess);
        return 0;
    }

    // DLL 路径: 默认取 memtrack_inject.exe 同目录下的 MemTrack.dll
    std::wstring dllPath;
    if (argc >= 3) {
        dllPath = widenArg(argv[2]);
    } else {
        wchar_t self[MAX_PATH * 2];
        const DWORD n = GetModuleFileNameW(nullptr, self, MAX_PATH * 2);
        if (!n) {
            CloseHandle(hProcess);
            return 1;
        }
        std::wstring p(self, n);
        const size_t slash = p.find_last_of(L"\\/");
        if (slash != std::wstring::npos)
            p = p.substr(0, slash);
        dllPath = p + L"\\MemTrack.dll";
    }

    // 1) 把 DLL 路径写进目标进程
    const size_t bytes = (dllPath.size() + 1) * sizeof(wchar_t);
    void *remotePath = VirtualAllocEx(hProcess, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remotePath) {
        printf("VirtualAllocEx failed (error %lu)\n", GetLastError());
        CloseHandle(hProcess);
        return 1;
    }
    if (!writeRemote(hProcess, remotePath, dllPath.c_str(), bytes)) {
        printf("WriteProcessMemory failed (error %lu)\n", GetLastError());
        VirtualFreeEx(hProcess, remotePath, 0, MEM_RELEASE);
        CloseHandle(hProcess);
        return 1;
    }

    // 2) 调目标进程的 LoadLibraryW
    const uintptr_t loadLibrary = remoteProc(pid, L"kernel32.dll", "LoadLibraryW");
    if (!loadLibrary) {
        printf("Cannot locate LoadLibraryW in target process\n");
        VirtualFreeEx(hProcess, remotePath, 0, MEM_RELEASE);
        CloseHandle(hProcess);
        return 1;
    }
    DWORD loadResult = 0;
    if (!callRemote(hProcess, loadLibrary, remotePath, 15000, &loadResult)) {
        printf("Remote LoadLibrary failed (error %lu)\n", GetLastError());
        VirtualFreeEx(hProcess, remotePath, 0, MEM_RELEASE);
        CloseHandle(hProcess);
        return 1;
    }
    VirtualFreeEx(hProcess, remotePath, 0, MEM_RELEASE);
    printf("LoadLibraryW returned 0x%lX\n", loadResult);
    if (!loadResult) {
        printf("LoadLibraryW in target returned NULL - DLL not loaded\n");
        dumpModules(pid);
        CloseHandle(hProcess);
        return 1;
    }

    // 3) 调用导出的 MemTrackStart
    const uintptr_t startFn = remoteProc(pid, L"MemTrack.dll", "MemTrackStart", dllPath);
    if (!startFn) {
        printf("Cannot find MemTrackStart export\n");
        printf("  dll path: %ls\n", dllPath.c_str());
        printf("  rva parsed from file: 0x%lX\n",
               (unsigned long)exportRvaFromFile(dllPath, "MemTrackStart"));
        printf("  module base in target: 0x%lX\n",
               (unsigned long)remoteModuleBase(pid, L"MemTrack.dll"));
        dumpModules(pid);
        CloseHandle(hProcess);
        return 1;
    }
    if (!callRemote(hProcess, startFn, nullptr, 8000)) {
        printf("Calling MemTrackStart failed (error %lu)\n", GetLastError());
        CloseHandle(hProcess);
        return 1;
    }

    printf("Injected into PID %lu and started recording.\n", pid);
    printf("Finish with:  memtrack_inject %lu --stop\n", pid);
    CloseHandle(hProcess);
    return 0;
}
