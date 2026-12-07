#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// heapbug.exe —— 故意制造堆损坏的小程序
//
// 用途: 给 Application Verifier (Heaps 检查器) 和 PageHeap 一个【真实的违规目标】。
//       只验证"appverif -enable 成功"是没有意义的, 必须看到"违规被检测到并报出地址"。
//
// 用法:
//   heapbug.exe <mode>      mode = overflow | doublefree | uaf | leak | all
//   heapbug.exe --list
//
// 退出码:
//   0  = 没触发违规 (leak 模式属于正常)
//   3  = 自身检测到崩溃被拦截
//   其他 = 崩溃(访问违例 0xC0000005 等), 这是"违规生效"的证据
// ---------------------------------------------------------------------------

static void say(const char* fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n > 0) {
        fputs(buf, stdout);
        fflush(stdout);
    }
}

// 注意: 必须用【默认进程堆】(GetProcessHeap), 不能用 HeapCreate 私有堆。
// 原因: PageHeap 只替换默认进程堆的实现; HeapCreate 出来的私有堆不经过
//       PageHeap, Application Verifier 的 Heaps 检查器也基本不覆盖它。
//       (实测踩过: 用 HeapCreate 时 PageHeap 明明 "page heap enabled",
//        但越界写完全没被检测到。)
//
// 堆缓冲区溢出: 申请 64 字节, 往末尾之后写 64 字节
static int do_overflow(void)
{
    say("[heapbug] overflow: 默认堆分配 64 字节, 越界写入 64 字节 ...\n");
    HANDLE h = GetProcessHeap();
    char* p = (char*)HeapAlloc(h, 0, 64);
    if (!p) { say("[heapbug] HeapAlloc 失败\n"); return 1; }
    memset(p, 'A', 64);
    // 关键: 越界写
    memset(p + 64, 'B', 64);
    say("[heapbug] overflow: 越界写已执行 (如果没崩, 说明检查器没开)\n");
    return 0;
}

// double free
static int do_doublefree(void)
{
    say("[heapbug] doublefree: 默认堆分配 128 字节后连续 free 两次 ...\n");
    HANDLE h = GetProcessHeap();
    char* p = (char*)HeapAlloc(h, 0, 128);
    if (!p) { say("[heapbug] HeapAlloc 失败\n"); return 1; }
    memset(p, 'C', 128);
    HeapFree(h, 0, p);
    say("[heapbug] doublefree: 第一次 free 完成, 准备第二次 ...\n");
    HeapFree(h, 0, p);   // 关键: 二次释放
    say("[heapbug] doublefree: 第二次 free 已执行 (如果没崩, 说明检查器没开)\n");
    return 0;
}

// free 之后使用
static int do_uaf(void)
{
    say("[heapbug] uaf: 默认堆分配 96 字节, free 之后继续读写 ...\n");
    HANDLE h = GetProcessHeap();
    char* p = (char*)HeapAlloc(h, 0, 96);
    if (!p) { say("[heapbug] HeapAlloc 失败\n"); return 1; }
    memset(p, 'D', 96);
    HeapFree(h, 0, p);
    say("[heapbug] uaf: 已 free, 准备读写已释放内存 ...\n");
    volatile char sink = 0;
    for (int i = 0; i < 96; i += 16) sink = (char)(sink ^ p[i]);   // 关键: UAF 读
    say("[heapbug] uaf: 读到了 0x%02X (如果没崩, 说明检查器没开)\n", (unsigned char)sink);
    return 0;
}

// 故意泄漏: 不违规, 用来做对照组
static int do_leak(void)
{
    say("[heapbug] leak: 分配 4 块 x 1 MB 并且不释放 ...\n");
    for (int i = 0; i < 4; i++) {
        void* p = HeapAlloc(GetProcessHeap(), 0, 1024 * 1024);
        if (!p) { say("[heapbug] HeapAlloc 失败\n"); return 1; }
        memset(p, i, 1024 * 1024);
    }
    say("[heapbug] leak: 4 MB 已泄漏(故意), 正常退出\n");
    return 0;
}

// 驻留模式: 分配若干块 1 MB, 把**每块的地址打印出来**, 然后保持进程存活一段时间。
// 用途: 给调试器的块级查询(!heap -x / !heap -l)提供可复现的输入地址 ——
//      这些命令必须拿到"一个用户数据块的地址", 而进程不打印地址就没法喂。
static int do_hold(int durationMs, int blocks)
{
    say("[heapbug] hold: 分配 %d 块 x 1 MB, 打印地址后驻留 %d ms ...\n", blocks, durationMs);
    for (int i = 0; i < blocks; i++) {
        void* p = HeapAlloc(GetProcessHeap(), 0, 1024 * 1024);
        if (!p) { say("[heapbug] HeapAlloc 失败\n"); return 1; }
        memset(p, i, 1024 * 1024);
        say("[heapbug] HEAPBLOCK %p\n", p);
    }
    fflush(stdout);
    DWORD start = GetTickCount();
    while ((int)(GetTickCount() - start) < durationMs)
        Sleep(200);
    say("[heapbug] hold: 驻留结束, %d MB 全部泄漏(故意)\n", blocks);
    return 0;
}

// 常驻循环模式: 持续分配小块并保留, 用来做 UMDH / UST 的轻量目标。
// 用途: harness 初始化阶段有海量唯一分配栈, 会把 UST 数据库塞满
//       (umdh 报 "Stack Trace Database is full"), 拿不到任何栈。
//       这个模式分配量小且可预期, 适合验证 UMDH 链路本身。
static int do_loop(int durationMs)
{
    say("[heapbug] loop: 持续 %d ms, 每 50ms 分配 1 块 64 KB 并保留 ...\n", durationMs);
    int blocks = 0;
    DWORD start = GetTickCount();
    while ((int)(GetTickCount() - start) < durationMs) {
        void* p = HeapAlloc(GetProcessHeap(), 0, 64 * 1024);
        if (!p) { say("[heapbug] HeapAlloc 失败\n"); return 1; }
        memset(p, blocks & 0xFF, 64 * 1024);
        blocks++;
        Sleep(50);
    }
    say("[heapbug] loop: 共分配 %d 块, 正常退出\n", blocks);
    return 0;
}

int main(int argc, char** argv)
{
    const char* mode = (argc >= 2) ? argv[1] : "all";
    if (strcmp(mode, "--list") == 0) {
        say("modes: overflow | doublefree | uaf | leak | all | loop <ms> | hold <ms> [blocks]\n");
        return 0;
    }
    if (strcmp(mode, "hold") == 0) {
        int ms = (argc >= 3) ? atoi(argv[2]) : 60000;
        int blocks = (argc >= 4) ? atoi(argv[3]) : 4;
        return do_hold(ms, blocks);
    }
    if (strcmp(mode, "loop") == 0) {
        int ms = (argc >= 3) ? atoi(argv[2]) : 30000;
        return do_loop(ms);
    }
    say("[heapbug] pid=%lu mode=%s\n", GetCurrentProcessId(), mode);

    if (strcmp(mode, "overflow") == 0)    return do_overflow();
    if (strcmp(mode, "doublefree") == 0)  return do_doublefree();
    if (strcmp(mode, "uaf") == 0)         return do_uaf();
    if (strcmp(mode, "leak") == 0)        return do_leak();

    if (strcmp(mode, "all") == 0) {
        int rc = 0;
        rc |= do_overflow();
        rc |= do_doublefree();
        rc |= do_uaf();
        rc |= do_leak();
        return rc;
    }
    say("[heapbug] 未知 mode: %s\n", mode);
    return 64;
}
