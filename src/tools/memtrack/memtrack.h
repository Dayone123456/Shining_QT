#pragma once

// ---------------------------------------------------------------------------
// memtrack —— 进程内分配点归因器
//
// 解决的问题: "提交量涨了 1 GB, 但不知道是谁分配的"。
// 做法:   拦截 RtlAllocateHeap / RtlReAllocateHeap / RtlFreeHeap / VirtualAlloc /
//         VirtualFree 这些真正的分配入口, 只记录 >= 阈值的分配, 并用
//         RtlCaptureStackBackTrace 抓下调用栈; 落盘时用 DbgHelp 符号化。
//
// 两种用法:
//   1) 静态链接: 在自己的进程里调用 memtrack::start()/stop(), 零侵入。
//   2) 动态注入: 把 MemTrack.dll 注入已经跑起来的进程 (memtrack_inject.exe),
//      DLL 通过环境变量自动开启, 不需要改动目标程序。
//
// 注意: 拦截只能看到"进程内经过这些 API 的分配"。驱动/系统分配、视频解码器
//       自己 mmap 的驱动内存、以及通过 NtAllocateVirtualMemory 之外的私有
//       系统例程进行的分配都可能漏网, 需要配合 memvad 的 VAD 视图交叉验证。
// ---------------------------------------------------------------------------

#include <cstdint>
#include <string>

#ifdef MEMTRACK_BUILD_DLL
#  define MEMTRACK_API __declspec(dllexport)
#else
#  define MEMTRACK_API
#endif

namespace memtrack {

enum AllocKind
{
    KindHeap = 0,      // RtlAllocateHeap / RtlReAllocateHeap
    KindVirtual = 1,   // VirtualAlloc
};

struct Options
{
    // 只记录不小于该大小的分配 (字节)。默认 1 MB —— 小分配噪声太大。
    uint64_t minBytes = 1ull << 20;
    // 抓取的最大栈帧数
    int stackDepth = 24;
    // 报告输出路径 (空则不落盘)
    std::string outputPath;
    // 落盘时是否符号化 (需要 PDB)
    bool symbolize = true;
    // 符号搜索路径 (可加多个, 分号分隔)
    std::string symbolPath;
    // 自动开启定时落盘 (秒), 0 表示不开启
    int flushIntervalSec = 0;
    // 是否拦截 VirtualAlloc (大块内存, 例如纹理/图集)
    bool hookVirtualAlloc = true;
};

MEMTRACK_API bool start(const Options &options);
MEMTRACK_API void stop();
MEMTRACK_API void dump(const std::string &path);

// 已记录的分配条数 / 字节数 (便于程序内自检)
MEMTRACK_API uint64_t recordedCount();
MEMTRACK_API uint64_t recordedBytes();
MEMTRACK_API uint64_t liveBytes();
MEMTRACK_API uint64_t droppedCount();

} // namespace memtrack
