#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <string>

// late_load_host.exe —— "后加载 DLL" 回归测试的宿主
//
// 流程:
//   1. 打印 READY, 然后等 go 文件出现 (用文件做握手, 避免时序竞态)
//   2. LoadLibrary 加载 late_load.dll —— 这一步发生在 memtrack 注入**之后**,
//      所以 late_load.dll 的 IAT 槽位一开始没被改写
//   3. 调 LateAlloc 分配一大块内存并保留
//   4. 等 stop 文件出现再退出 (或者超时退出)
//
// 输出全部用 ASCII, 避免控制台代码页导致乱码。

namespace {

bool waitForFile(const wchar_t *path, DWORD timeoutMs)
{
    const DWORD step = 50;
    DWORD waited = 0;
    while (waited < timeoutMs) {
        const DWORD attr = GetFileAttributesW(path);
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY))
            return true;
        Sleep(step);
        waited += step;
    }
    return false;
}

} // namespace

int wmain(int argc, wchar_t **argv)
{
    std::wstring dllPath;
    std::wstring goFile;
    std::wstring stopFile;
    unsigned long long allocBytes = 8ull << 20;   // 8 MB
    long freeAfterMs = -1;                       // >=0: 分配后等这么久就 FreeLibrary
    std::wstring viaMode = L"direct";            // direct | gpa

    for (int i = 1; i + 1 < argc; i += 2) {
        const std::wstring key = argv[i];
        const std::wstring val = argv[i + 1];
        if (key == L"--dll")
            dllPath = val;
        else if (key == L"--go-file")
            goFile = val;
        else if (key == L"--stop-file")
            stopFile = val;
        else if (key == L"--bytes")
            allocBytes = _wtoi64(val.c_str());
        else if (key == L"--free-after")
            freeAfterMs = _wtoi(val.c_str());
        else if (key == L"--via")
            viaMode = val;
    }

    if (dllPath.empty() || goFile.empty()) {
        fprintf(stderr, "usage: late_load_host --dll <path> --go-file <path>"
                        " [--stop-file <path>] [--bytes N]\n");
        return 2;
    }

    printf("READY\n");
    fflush(stdout);

    if (!waitForFile(goFile.c_str(), 120000)) {
        fprintf(stderr, "TIMEOUT waiting for go file\n");
        return 3;
    }

    HMODULE h = LoadLibraryW(dllPath.c_str());
    if (!h) {
        fprintf(stderr, "LoadLibrary failed, error=%lu\n", GetLastError());
        return 4;
    }

    typedef void *(WINAPI *PFN_LateAlloc)(size_t);
    const char *exportName = (viaMode == L"gpa") ? "LateAllocViaGetProcAddress" : "LateAlloc";
    PFN_LateAlloc lateAlloc =
        reinterpret_cast<PFN_LateAlloc>(GetProcAddress(h, exportName));
    if (!lateAlloc) {
        fprintf(stderr, "GetProcAddress(%s) failed\n", exportName);
        return 5;
    }

    void *p = lateAlloc(static_cast<size_t>(allocBytes));
    printf("ALLOCATED %p %llu\n", p, allocBytes);
    fflush(stdout);

    if (freeAfterMs >= 0) {
        // 卸载掉这个 DLL: 用来验证"模块卸载后, 还原 IAT 时不会往已释放的
        // 页面写"(那会直接把被测进程写崩)。
        Sleep(static_cast<DWORD>(freeAfterMs));
        const BOOL ok = FreeLibrary(h);
        printf("UNLOADED %d\n", ok ? 1 : 0);
        fflush(stdout);
    }

    if (!stopFile.empty())
        waitForFile(stopFile.c_str(), 120000);
    else
        Sleep(30000);
    return 0;
}
