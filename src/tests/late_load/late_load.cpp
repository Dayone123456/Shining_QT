#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// late_load.dll —— memtrack "后加载 DLL" 回归测试用的靶子 DLL
//
// 它故意 **从 ntdll.dll 直接导入** RtlAllocateHeap:
//   只有走本 DLL 自己的 IAT 槽位, 才可能被 memtrack 的 IAT 改写捕获。
//   如果这里改用 malloc, 分配会经由 ucrtbase 的 IAT 槽位(那个槽位在进程
//   启动时就已经被改写了), 根本测不到"后加载模块"这条路径 —— 测了等于没测。
//
// 导出:
//   LateAlloc(bytes)  分配一块内存并**故意不释放**, 让它在报告里表现为"仍存活"
//   LateAllocGet()    取回那块内存 (防止被优化掉)
//
// 链接: ntdll.lib (提供 RtlAllocateHeap 的导入库)

#pragma comment(lib, "ntdll.lib")

extern "C" __declspec(dllimport) PVOID __stdcall RtlAllocateHeap(HANDLE heap, DWORD flags, SIZE_T size);

namespace {

void *g_keep = nullptr;
void *g_keep_gpa = nullptr;

} // namespace

// 另一条路径: 用 GetProcAddress 直接取 ntdll 的导出地址。
//
// 这种调用**没有 IAT 槽位**(它拿到的是 ntdll 导出表的地址, 不是本 DLL 导入表
// 里的槽位), 所以靠 IAT 改写抓不到 —— 只有把 GetProcAddress 本身也拦下来,
// 在它返回时把地址换成 hook, 才拦得住。
extern "C" __declspec(dllexport) void *WINAPI LateAllocViaGetProcAddress(size_t bytes)
{
    typedef PVOID(__stdcall *PFN_RtlAllocateHeap)(HANDLE, DWORD, SIZE_T);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll)
        return nullptr;
    PFN_RtlAllocateHeap fn =
        reinterpret_cast<PFN_RtlAllocateHeap>(GetProcAddress(ntdll, "RtlAllocateHeap"));
    if (!fn)
        return nullptr;
    void *p = fn(GetProcessHeap(), 0, bytes);
    g_keep_gpa = p;   // 故意不释放
    return p;
}

extern "C" __declspec(dllexport) void *WINAPI LateAlloc(size_t bytes)
{
    // 直接调 ntdll 的 RtlAllocateHeap: 本 DLL 的 IAT 里有一个指向它的槽位。
    // memtrack 只要把这个槽位改掉, 这次分配就会被记录下来。
    void *p = RtlAllocateHeap(GetProcessHeap(), 0, bytes);
    g_keep = p;   // 故意不释放 -> 报告里应显示为 live
    return p;
}

extern "C" __declspec(dllexport) void *WINAPI LateAllocGet()
{
    return g_keep;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
