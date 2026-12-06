// test_dhook.cpp —— dhook.dll 的独立自测宿主
//
// 目的: 把"注入"和"hook 本身"两件事分开验证。
// 如果本程序能打 dhook-*.jsonl 里有 rtllalloc/alloc 记录, 说明 hook 逻辑没问题;
// 如果没有, 问题在 hook 实现; 如果注入后进程直接崩, 问题在 Detours 事务。
//
// 编译 (在 VS x64 Native Tools 提示符里):
//   cl /nologo /EHsc /utf-8 /MD test_dhook.cpp /Fe:test_dhook.exe
// 运行:
//   test_dhook.exe [dhook.dll 的绝对路径]

#include <windows.h>
#include <cstdio>
#include <cstdlib>

int main(int argc, char **argv)
{
    wchar_t dllPath[MAX_PATH * 2];
    if (argc > 1) {
        MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, dllPath, MAX_PATH * 2);
    } else {
        GetModuleFileNameW(nullptr, dllPath, MAX_PATH * 2);
        wchar_t *slash = wcsrchr(dllPath, L'\\');
        if (slash) {
            *slash = 0;
            wcscat_s(dllPath, MAX_PATH * 2, L"\\dhook.dll");
        }
    }
    printf("loading %ls\n", dllPath);
    HMODULE h = LoadLibraryW(dllPath);
    if (!h) {
        printf("LoadLibrary failed, error %lu\n", GetLastError());
        return 1;
    }
    printf("loaded, waiting for hook install...\n");
    Sleep(800);

    void *p = VirtualAlloc(nullptr, 64ull * 1024 * 1024, MEM_COMMIT | MEM_RESERVE,
                           PAGE_READWRITE);
    printf("VirtualAlloc -> %p\n", p);

    void *q = malloc(32ull * 1024 * 1024);
    printf("malloc(32MB) -> %p\n", q);

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    typedef void *(*Alloc_t)(void *, unsigned long, size_t);
    Alloc_t rtl = (Alloc_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlAllocateHeap");
    if (rtl) {
        void *r = rtl(GetProcessHeap(), 0, 16ull * 1024 * 1024);
        printf("RtlAllocateHeap(16MB) -> %p\n", r);
    }

    Sleep(800);
    printf("done, check dhook-<pid>.jsonl\n");
    return 0;
}
