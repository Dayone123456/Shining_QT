#pragma once

#include <QDateTime>
#include <QString>
#include <QVector>

// ---------------------------------------------------------------------------
// 进程内存探针 (Windows)
// ---------------------------------------------------------------------------
// 区分四类指标：
//   * 工作内存 (Working Set)   —— 物理驻留页, Task Manager "内存"
//   * 私有工作集 (Private WS)   —— Task Manager "内存(专用工作集)"
//   * 提交量   (Commit)         —— 已提交/保留的物理页, PrivateUsage
//   * 虚拟内存 (Virtual Size)   —— 进程占用的地址空间 (MEM_COMMIT + MEM_RESERVE)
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
    quint64 workingSetTrimmed = 0;     // EmptyWorkingSet 之后的真实驻留
    quint64 peakWorkingSet = 0;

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
    qint64 workingSet = 0;          // 工作集增量 (未裁剪, 与任务管理器一致)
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
    // 取一次内存快照。trimWorkingSet = true 时, 先调用 EmptyWorkingSet 强制把
    // 冷页换出, 再重新采样, 得到"真实占用"的数字。
    static Snapshot take(const QString &label, bool trimWorkingSet = false);

    // 后 - 前
    static Delta diff(const Snapshot &before, const Snapshot &after);

    // 让操作系统立刻收回物理页 (只影响工作集, 不影响提交量)
    static void trimProcessWorkingSet();

    static QString formatBytes(quint64 bytes);
    static QString formatDelta(qint64 bytes);

    // 找出增长/收缩最多的内存区域, 用于定位是堆、镜像还是映射文件
    static QVector<RegionInfo> topGrowingRegions(const Snapshot &before, const Snapshot &after, int topN = 5);
    static int countDisappearedRegions(const Snapshot &before, const Snapshot &after);
};

} // namespace mem
