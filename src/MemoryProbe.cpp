#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#define PSAPI_VERSION 2
#include <psapi.h>
#include <tlhelp32.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <vector>

#include "MemoryProbe.h"

#include <QHash>
#include <algorithm>

namespace mem {

namespace {

using Microsoft::WRL::ComPtr;
std::vector<ComPtr<IDXGIAdapter3>> gpuAdapters;

void sampleGpu(Snapshot &s)
{
    s.gpuAdapterCount = int(gpuAdapters.size());
    auto sumSegment = [](DXGI_MEMORY_SEGMENT_GROUP group, int &sampled) {
        qint64 total = 0;
        for (const auto &adapter : gpuAdapters) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (SUCCEEDED(adapter->QueryVideoMemoryInfo(0, group, &info))) {
                total += qint64(info.CurrentUsage);
                ++sampled;
            }
        }
        return sampled ? total : qint64(-1);
    };
    s.gpuLocal = sumSegment(DXGI_MEMORY_SEGMENT_GROUP_LOCAL, s.gpuLocalAdapters);
    s.gpuNonLocal = sumSegment(DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, s.gpuNonLocalAdapters);
}

quint64 currentThreadCount()
{
    const DWORD pid = GetCurrentProcessId();
    quint64 count = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    THREADENTRY32 te;
    ZeroMemory(&te, sizeof(te));
    te.dwSize = sizeof(te);
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID == pid)
                ++count;
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    return count;
}

} // namespace

void Probe::enableGpuSampling()
{
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()))))
        return;
    for (UINT index = 0; ; ++index) {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(index, adapter.GetAddressOf())))
            break;
        DXGI_ADAPTER_DESC1 desc{};
        ComPtr<IDXGIAdapter3> query;
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            && SUCCEEDED(adapter.As(&query)))
            gpuAdapters.push_back(query);
    }
}

bool Probe::trimProcessWorkingSet()
{
    // -1 表示"尽可能多地裁剪", 该调用不会释放任何提交量, 仅尝试将页面移出进程工作集
    return EmptyWorkingSet(GetCurrentProcess()) != FALSE;
}

Snapshot Probe::take(const QString &label, bool trimWorkingSet, bool collectRegions)
{
    Snapshot s;
    s.label = label;
    sampleGpu(s);
    s.time = QDateTime::currentDateTime();

    PROCESS_MEMORY_COUNTERS_EX pmc;
    ZeroMemory(&pmc, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pmc),
                             sizeof(pmc))) {
        s.workingSet = pmc.WorkingSetSize;
        s.peakWorkingSet = pmc.PeakWorkingSetSize;
        s.privateUsage = pmc.PrivateUsage;
        s.peakPrivateUsage = pmc.PeakPagefileUsage;
        s.pagefileUsage = pmc.PagefileUsage;
    }

    // 枚举整个用户态地址空间
    MEMORY_BASIC_INFORMATION mbi;
    ZeroMemory(&mbi, sizeof(mbi));
    ULONG_PTR address = 0;
    while (VirtualQueryEx(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi))
           == sizeof(mbi)) {
        const ULONG_PTR next = reinterpret_cast<ULONG_PTR>(mbi.BaseAddress) + mbi.RegionSize;

        if (collectRegions) {
            RegionInfo r;
            r.base = reinterpret_cast<ULONG_PTR>(mbi.BaseAddress);
            r.size = mbi.RegionSize;
            r.state = mbi.State;
            r.type = mbi.Type;
            r.protect = mbi.Protect;
            s.regions.append(r);
        }
        ++s.regionCount;

        if (mbi.State != MEM_FREE)
            s.virtualTotal += mbi.RegionSize;

        if (mbi.State == MEM_COMMIT) {
            s.commitTotal += mbi.RegionSize;
            if (mbi.Type == MEM_PRIVATE)
                s.privateCommit += mbi.RegionSize;
            else if (mbi.Type == MEM_IMAGE)
                s.imageCommit += mbi.RegionSize;
            else if (mbi.Type == MEM_MAPPED)
                s.mappedCommit += mbi.RegionSize;
        } else if (mbi.State == MEM_RESERVE) {
            s.reservedTotal += mbi.RegionSize;
        } else if (mbi.State == MEM_FREE) {
            s.freeTotal += mbi.RegionSize;
            if (mbi.RegionSize > s.largestFree)
                s.largestFree = mbi.RegionSize;
        }

        if (next <= address)
            break;
        address = next;
    }

    DWORD handles = 0;
    if (GetProcessHandleCount(GetCurrentProcess(), &handles))
        s.handleCount = handles;
    s.threadCount = currentThreadCount();

    if (trimWorkingSet && trimProcessWorkingSet()) {
        PROCESS_MEMORY_COUNTERS_EX p2;
        ZeroMemory(&p2, sizeof(p2));
        p2.cb = sizeof(p2);
        if (GetProcessMemoryInfo(GetCurrentProcess(),
                                 reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&p2),
                                 sizeof(p2))) {
            s.trimmed = true;
            s.workingSetTrimmed = p2.WorkingSetSize;
        }
    }
    return s;
}

Delta Probe::diff(const Snapshot &before, const Snapshot &after)
{
    Delta d;
    d.workingSet = static_cast<qint64>(after.workingSet)
                 - static_cast<qint64>(before.workingSet);
    d.workingSetTrimmed = static_cast<qint64>(after.workingSetTrimmed)
                        - static_cast<qint64>(before.workingSetTrimmed);
    d.privateUsage = static_cast<qint64>(after.privateUsage)
                   - static_cast<qint64>(before.privateUsage);
    d.virtualTotal = static_cast<qint64>(after.virtualTotal)
                   - static_cast<qint64>(before.virtualTotal);
    d.commitTotal = static_cast<qint64>(after.commitTotal)
                  - static_cast<qint64>(before.commitTotal);
    d.reservedTotal = static_cast<qint64>(after.reservedTotal)
                    - static_cast<qint64>(before.reservedTotal);
    d.privateCommit = static_cast<qint64>(after.privateCommit)
                    - static_cast<qint64>(before.privateCommit);
    d.imageCommit = static_cast<qint64>(after.imageCommit)
                  - static_cast<qint64>(before.imageCommit);
    d.mappedCommit = static_cast<qint64>(after.mappedCommit)
                   - static_cast<qint64>(before.mappedCommit);
    d.handleCount = static_cast<qint64>(after.handleCount)
                  - static_cast<qint64>(before.handleCount);
    d.threadCount = static_cast<qint64>(after.threadCount)
                  - static_cast<qint64>(before.threadCount);
    return d;
}

QString Probe::formatBytes(quint64 bytes)
{
    const double kb = static_cast<double>(bytes) / 1024.0;
    const double mb = kb / 1024.0;
    const double gb = mb / 1024.0;
    if (gb >= 1.0)
        return QString::asprintf("%.2f GB", gb);
    if (mb >= 1.0)
        return QString::asprintf("%.2f MB", mb);
    if (kb >= 1.0)
        return QString::asprintf("%.1f KB", kb);
    return QString::asprintf("%lld B", static_cast<long long>(bytes));
}

QString Probe::formatDelta(qint64 bytes)
{
    const quint64 magnitude = bytes < 0 ? quint64(-(bytes + 1)) + 1 : quint64(bytes);
    const QString s = formatBytes(magnitude);
    if (bytes < 0)
        return QStringLiteral("-") + s;
    return QStringLiteral("+") + s;
}

QVector<RegionInfo> Probe::topGrowingRegions(const Snapshot &before, const Snapshot &after, int topN)
{
    QHash<quintptr, quint64> beforeSizes;
    for (const RegionInfo &r : before.regions)
        beforeSizes.insert(r.base, r.size);

    struct Growth
    {
        RegionInfo region;
        qint64 delta = 0;
    };
    QVector<Growth> growths;
    for (const RegionInfo &r : after.regions) {
        const quint64 old = beforeSizes.value(r.base, 0);
        const qint64 d = static_cast<qint64>(r.size) - static_cast<qint64>(old);
        if (d > 0) {
            Growth g;
            g.region = r;
            g.delta = d;
            growths.append(g);
        }
    }
    std::sort(growths.begin(), growths.end(), [](const Growth &a, const Growth &b) {
        return a.delta > b.delta;
    });

    QVector<RegionInfo> result;
    for (int i = 0; i < growths.size() && i < topN; ++i)
        result.append(growths.at(i).region);
    return result;
}

int Probe::countDisappearedRegions(const Snapshot &before, const Snapshot &after)
{
    QHash<quintptr, quint64> afterSizes;
    for (const RegionInfo &r : after.regions)
        afterSizes.insert(r.base, r.size);

    int vanished = 0;
    for (const RegionInfo &r : before.regions) {
        if (!afterSizes.contains(r.base))
            ++vanished;
    }
    return vanished;
}

} // namespace mem
