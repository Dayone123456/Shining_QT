#pragma once

#include <QDateTime>
#include <QString>
#include <QVector>

// ---------------------------------------------------------------------------
// 进程内存探针 (Windows)
// ---------------------------------------------------------------------------
// 工作集是进程当前驻留页总量，包含共享页。PrivateUsage 是私有提交量。
// virtualTotal 汇总已保留与已提交的地址区间。DXGI 分段用量按需采集。
namespace mem {

struct RegionInfo
{
    quintptr base = 0;
    quint64 size = 0;
    quint32 state = 0;    // MEM_COMMIT / MEM_RESERVE / MEM_FREE
    uint32_t type = 0;    // MEM_PRIVATE / MEM_IMAGE / MEM_MAPPED
    quint32 protect = 0;
};

struct Snapshot
{
    QString label;
    QDateTime time;
    bool trimmed = false;        // 采样前是否强制裁剪过工作集

    // ---- 工作内存 (物理驻留) ----
    quint64 workingSet = 0;            // 原始工作集
    quint64 workingSetTrimmed = 0;     // EmptyWorkingSet 成功后的瞬时驻留
    quint64 peakWorkingSet = 0;
    quint64 peakPrivateUsage = 0;
    int gpuAdapterCount = 0;
    int gpuLocalAdapters = 0;
    int gpuNonLocalAdapters = 0;
    qint64 gpuLocal = -1;
    qint64 gpuNonLocal = -1;

    // ---- 提交量 ----
    quint64 privateUsage = 0;   // 私有提交 (Task Manager "提交大小")
    quint64 pagefileUsage = 0;

    // ---- 虚拟地址空间 ----
    quint64 virtualTotal = 0;    // 非 MEM_FREE 区域总大小 (虚拟大小)
    quint64 commitTotal = 0;     // MEM_COMMIT 区域总大小
    quint64 reservedTotal = 0;   // MEM_RESERVE 区域总大小
    quint64 privateCommit = 0;
    quint64 imageCommit = 0;
    quint64 mappedCommit = 0;
    quint64 freeTotal = 0;
    quint64 largestFree = 0;

    quint64 regionCount = 0;
    quint64 handleCount = 0;
    quint64 threadCount = 0;

    QVector<RegionInfo> regions;
};

struct Delta
{
    qint64 workingSet = 0;          // 两个原始工作集读数之差
    qint64 workingSetTrimmed = 0;    // 裁剪后的工作集增量
    qint64 workingSetReclaimable = 0;// 还能被 OS 换出的部分
    qint64 privateUsage = 0;
    qint64 virtualTotal = 0;
    qint64 commitTotal = 0;
    qint64 reservedTotal = 0;
    qint64 privateCommit = 0;
    qint64 imageCommit = 0;
    qint64 mappedCommit = 0;
    qint64 handleCount = 0;
    qint64 threadCount = 0;
};

class Probe
{
public:
    // 取一次内存快照。trimWorkingSet = true 时, 先采集原始值，
    // 再调用 EmptyWorkingSet 并采集裁剪后的工作集。
    static Snapshot take(const QString &label, bool trimWorkingSet = false, bool collectRegions = false);

    // 后 - 前
    static Delta diff(const Snapshot &before, const Snapshot &after);

    // 让操作系统立刻收回物理页 (只影响工作集, 不影响提交量)
    static bool trimProcessWorkingSet();
    static void enableGpuSampling();

    static QString formatBytes(quint64 bytes);
    static QString formatDelta(qint64 bytes);

    // 找出增长/收缩最多的内存区域, 用于定位是堆、镜像还是映射文件
    static QVector<RegionInfo> topGrowingRegions(const Snapshot &before, const Snapshot &after, int topN = 5);
    static int countDisappearedRegions(const Snapshot &before, const Snapshot &after);
};

} // namespace mem
