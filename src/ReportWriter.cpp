#include "ReportWriter.h"

#include <QDateTime>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTextStream>

namespace report {

namespace {

QJsonObject snapshotToJson(const mem::Snapshot &s)
{
    QJsonObject o;
    o.insert(QStringLiteral("label"), s.label);
    o.insert(QStringLiteral("time"), s.time.toString(Qt::ISODate));
    o.insert(QStringLiteral("workingSet"), static_cast<double>(s.workingSet));
    o.insert(QStringLiteral("workingSetTrimmed"), static_cast<double>(s.workingSetTrimmed));
    o["peakPrivateUsage"] = qint64(s.peakPrivateUsage);
    o["trimmed"] = s.trimmed;
    o["gpuAdapterCount"] = s.gpuAdapterCount;
    o["gpuLocalAdapters"] = s.gpuLocalAdapters;
    o["gpuNonLocalAdapters"] = s.gpuNonLocalAdapters;
    o["gpuLocalBytes"] = s.gpuLocal < 0 ? QJsonValue() : QJsonValue(s.gpuLocal);
    o["gpuNonLocalBytes"] = s.gpuNonLocal < 0 ? QJsonValue() : QJsonValue(s.gpuNonLocal);
    o.insert(QStringLiteral("peakWorkingSet"), static_cast<double>(s.peakWorkingSet));
    o.insert(QStringLiteral("privateUsage"), static_cast<double>(s.privateUsage));
    o.insert(QStringLiteral("pagefileUsage"), static_cast<double>(s.pagefileUsage));
    o.insert(QStringLiteral("virtualTotal"), static_cast<double>(s.virtualTotal));
    o.insert(QStringLiteral("commitTotal"), static_cast<double>(s.commitTotal));
    o.insert(QStringLiteral("reservedTotal"), static_cast<double>(s.reservedTotal));
    o.insert(QStringLiteral("privateCommit"), static_cast<double>(s.privateCommit));
    o.insert(QStringLiteral("imageCommit"), static_cast<double>(s.imageCommit));
    o.insert(QStringLiteral("mappedCommit"), static_cast<double>(s.mappedCommit));
    o.insert(QStringLiteral("freeTotal"), static_cast<double>(s.freeTotal));
    o.insert(QStringLiteral("largestFree"), static_cast<double>(s.largestFree));
    o.insert(QStringLiteral("regionCount"), static_cast<double>(s.regionCount));
    o.insert(QStringLiteral("handleCount"), static_cast<double>(s.handleCount));
    o.insert(QStringLiteral("threadCount"), static_cast<double>(s.threadCount));
    return o;
}

QJsonObject deltaToJson(const mem::Delta &d)
{
    QJsonObject o;
    o.insert(QStringLiteral("workingSet"), static_cast<double>(d.workingSet));
    o.insert(QStringLiteral("workingSetTrimmed"), static_cast<double>(d.workingSetTrimmed));
    o.insert(QStringLiteral("privateUsage"), static_cast<double>(d.privateUsage));
    o.insert(QStringLiteral("virtualTotal"), static_cast<double>(d.virtualTotal));
    o.insert(QStringLiteral("commitTotal"), static_cast<double>(d.commitTotal));
    o.insert(QStringLiteral("reservedTotal"), static_cast<double>(d.reservedTotal));
    o.insert(QStringLiteral("privateCommit"), static_cast<double>(d.privateCommit));
    o.insert(QStringLiteral("imageCommit"), static_cast<double>(d.imageCommit));
    o.insert(QStringLiteral("mappedCommit"), static_cast<double>(d.mappedCommit));
    o.insert(QStringLiteral("handleCount"), static_cast<double>(d.handleCount));
    o.insert(QStringLiteral("threadCount"), static_cast<double>(d.threadCount));
    return o;
}

QString deltaCell(qint64 bytes)
{
    return mem::Probe::formatDelta(bytes);
}

} // namespace

bool writeJson(const QString &path, const scenario::RunReport &rep)
{
    QJsonObject root;
    QJsonObject meta;
    meta.insert(QStringLiteral("generatedAt"), QDateTime::currentDateTime().toString(Qt::ISODate));
    meta.insert(QStringLiteral("platform"), rep.platform);
    meta.insert(QStringLiteral("rhiBackend"), rep.rhiBackend);
    meta.insert(QStringLiteral("renderLoop"), rep.renderLoop);
    meta.insert(QStringLiteral("pageSource"), rep.pageSource);
    meta.insert(QStringLiteral("pageKind"), scenario::pageKindKey(rep.kind));
    meta.insert(QStringLiteral("pageKindName"), scenario::pageKindName(rep.kind));
    meta.insert(QStringLiteral("durationMs"), static_cast<double>(rep.durationMs));
    meta["baseline"] = rep.trimBaseline ? "trimmed" : "natural";
    meta["control"] = rep.control;
    meta["warmupCycles"] = rep.warmupCycles;
    meta["measureCycles"] = rep.measureCycles;
    meta["settleMs"] = rep.settleMs;
    meta["pid"] = QCoreApplication::applicationPid();
    meta["renderPath"] = rep.kind == scenario::PageKind::Component ? "none" : (rep.headless ? "offscreen" : "window");
    meta["measurementFailed"] = rep.measurementFailed;
    root.insert(QStringLiteral("meta"), meta);
    root.insert(QStringLiteral("processStart"), snapshotToJson(rep.processStart));
    root.insert(QStringLiteral("processEnd"), snapshotToJson(rep.processEnd));
    // 常驻引擎的固定成本 (只有 engine / component 场景才有)
    if (!rep.residentEngine.label.isEmpty())
        root.insert(QStringLiteral("residentEngine"), snapshotToJson(rep.residentEngine));

    QJsonArray strategies;
    for (const scenario::StrategyResult &s : rep.strategies) {
        QJsonObject o;
        o.insert(QStringLiteral("key"), s.key);
        o.insert(QStringLiteral("name"), s.name);
        o.insert(QStringLiteral("description"), s.description);
        o.insert(QStringLiteral("supported"), s.supported);
        o.insert(QStringLiteral("note"), s.note);
        o.insert(QStringLiteral("snapshots"), QJsonObject{
            { QStringLiteral("base"), snapshotToJson(s.base) },
            { QStringLiteral("readback"), s.readback.label.isEmpty() ? QJsonValue() : QJsonValue(snapshotToJson(s.readback)) },
            { QStringLiteral("afterCtor"), snapshotToJson(s.afterCtor) },
            { QStringLiteral("afterCreate"), snapshotToJson(s.afterCreate) },
            { QStringLiteral("afterRender"), snapshotToJson(s.afterRender) },
            { QStringLiteral("afterRelease"), snapshotToJson(s.afterRelease) },
            { QStringLiteral("afterReleaseTrimmed"), snapshotToJson(s.afterReleaseTrimmed) }
        });
        o.insert(QStringLiteral("deltas"), QJsonObject{
            { QStringLiteral("ctorCost"), deltaToJson(s.ctorCost) },
            { QStringLiteral("qmlCost"), deltaToJson(s.qmlCost) },
            { QStringLiteral("sgCost"), deltaToJson(s.sgCost) },
            { QStringLiteral("createCost"), deltaToJson(s.createCost) },
            { QStringLiteral("returned"), deltaToJson(s.returned) },
            { QStringLiteral("residual"), deltaToJson(s.residual) },
            { QStringLiteral("reclaimable"), deltaToJson(s.reclaimable) }
        });
        if (!s.afterReleaseTrimmed.trimmed) {
            auto deltas = o["deltas"].toObject();
            deltas["reclaimable"] = QJsonValue::Null;
            o["deltas"] = deltas;
        }
        if (rep.kind == scenario::PageKind::Component) {
            auto deltas = o["deltas"].toObject();
            deltas["sgCost"] = QJsonValue::Null;
            o["deltas"] = deltas;
            auto snapshots = o["snapshots"].toObject();
            snapshots["afterRender"] = QJsonValue::Null;
            o["snapshots"] = snapshots;
        }
        o["vanishedRegions"] = s.vanishedRegions < 0 ? QJsonValue() : QJsonValue(s.vanishedRegions);
        strategies.append(o);
    }
    root.insert(QStringLiteral("strategies"), strategies);

    QJsonArray cycles;
    for (const scenario::CycleResult &c : rep.cycles) {
        QJsonObject o;
        o.insert(QStringLiteral("index"), c.index);
        o.insert(QStringLiteral("strategy"), c.strategyKey);
        o.insert(QStringLiteral("base"), snapshotToJson(c.base));
        if (rep.kind == scenario::PageKind::Component) {
            o["afterCreate"] = snapshotToJson(c.afterRender);
            o["afterRender"] = QJsonValue::Null;
        } else {
            o["afterRender"] = snapshotToJson(c.afterRender);
        }
        o.insert(QStringLiteral("afterRelease"), snapshotToJson(c.afterRelease));
        o.insert(QStringLiteral("createCost"), deltaToJson(c.createCost));
        o.insert(QStringLiteral("residual"), deltaToJson(c.residual));
        cycles.append(o);
    }
    root.insert(QStringLiteral("cycles"), cycles);

    QJsonArray warnings;
    for (const QString &w : rep.qmlWarnings)
        warnings.append(w);
    root.insert(QStringLiteral("warnings"), warnings);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return file.commit();
}

QString buildMarkdown(const scenario::RunReport &rep)
{
    QString md;
    QTextStream s(&md);
    const QChar bt = QChar(0x0060); // 反引号

    s << "# QML 页面内存占用测试结果" << Qt::endl << Qt::endl;
    s << "| 项 | 值 |" << Qt::endl;
    s << "| --- | --- |" << Qt::endl;
    s << "| 生成时间 | " << QDateTime::currentDateTime().toString(Qt::ISODate) << " |" << Qt::endl;
    s << "| 平台插件 (QT_QPA_PLATFORM) | " << rep.platform << " |" << Qt::endl;
    s << "| 渲染后端 (QSG_RHI_BACKEND) | " << rep.rhiBackend << " |" << Qt::endl;
    s << "| 渲染循环 (QSG_RENDER_LOOP) | " << rep.renderLoop << " |" << Qt::endl;
    s << "| 页面模型 | " << scenario::pageKindName(rep.kind) << " |" << Qt::endl;
    s << "| 工作集基线 | " << (rep.trimBaseline ? "强制裁剪" : "自然驻留") << " |" << Qt::endl;
    s << "| 试验 | " << (rep.control ? "空操作对照" : "页面生命周期") << " |" << Qt::endl;
    s << "| QML 文件 | " << bt << rep.pageSource << bt << " |" << Qt::endl;
    s << "| 本轮耗时 | " << rep.durationMs << " ms |" << Qt::endl;
    s << Qt::endl;

    if (!rep.qmlWarnings.isEmpty()) {
        s << "## 警告" << Qt::endl << Qt::endl;
        for (const QString &w : rep.qmlWarnings)
            s << "- " << w << Qt::endl;
        s << Qt::endl;
    }

    s << "阶段差值表示进程净变化。JSON 中 peakWorkingSet 与 peakPrivateUsage 是进程生命周期高水位。"
      << "显存字段为各硬件适配器节点 0 的分段成功读数之和。可查看成功数与适配器总数；该段全部缺失时为 null。" << Qt::endl << Qt::endl;
    s << "## 1. 创建一个 QML 页面的内存成本" << Qt::endl << Qt::endl;
    s << "采样点: " << bt << "基线" << bt << " = 页面创建前; " << bt << "容器构造" << bt
      << " = 窗口/引擎对象构造完; " << bt << "QML 实例化" << bt
      << " = QML 解析并生成对象树; " << bt << "首帧渲染" << bt << " = 场景图与渲染资源就绪。"
      << Qt::endl << Qt::endl;
    s << "| 阶段 | 虚拟内存 | 提交量 | 工作集 |" << Qt::endl;
    s << "| --- | --- | --- | --- |" << Qt::endl;

    for (const scenario::StrategyResult &r : rep.strategies) {
        if (!r.supported)
            continue;
        s << "| 基线 | " << mem::Probe::formatBytes(r.base.virtualTotal) << " | "
          << mem::Probe::formatBytes(r.base.privateUsage) << " | "
          << mem::Probe::formatBytes(r.base.workingSet) << " |" << Qt::endl;
        s << "| 容器构造 (" << scenario::pageKindName(rep.kind) << ") | "
          << deltaCell(r.ctorCost.virtualTotal) << " | " << deltaCell(r.ctorCost.privateUsage)
          << " | " << deltaCell(r.ctorCost.workingSet) << " |" << Qt::endl;
        s << "| QML 解析 + 对象树 | " << deltaCell(r.qmlCost.virtualTotal) << " | "
          << deltaCell(r.qmlCost.privateUsage) << " | " << deltaCell(r.qmlCost.workingSet) << " |" << Qt::endl;
        if (rep.kind == scenario::PageKind::Component)
            s << "| 首帧渲染 (场景图) | 不适用 | 不适用 | 不适用 |" << Qt::endl;
        else
            s << "| 首帧渲染 (场景图) | " << deltaCell(r.sgCost.virtualTotal) << " | "
          << deltaCell(r.sgCost.privateUsage) << " | " << deltaCell(r.sgCost.workingSet) << " |" << Qt::endl;
        s << "| **合计 (页面创建成本)** | **" << deltaCell(r.createCost.virtualTotal) << "** | **"
          << deltaCell(r.createCost.privateUsage) << "** | **" << deltaCell(r.createCost.workingSet)
          << "** |" << Qt::endl;
        break;
    }
    s << Qt::endl;

    s << "## 2. 释放手段对比矩阵" << Qt::endl << Qt::endl;
    s << bt << "归还" << bt << " = 创建完成读数减去释放后读数；" << bt << "残留" << bt
      << " = 释放后读数减去基线。" << Qt::endl << Qt::endl;
    s << "| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 进程末次裁剪工作集变化 | 线程变化 |"
      << Qt::endl;
    s << "| --- | --- | --- | --- | --- | --- | --- | --- | --- |" << Qt::endl;
    for (const scenario::StrategyResult &r : rep.strategies) {
        if (!r.supported) {
            s << "| " << r.name << " | 不支持 | - | - | - | - | - | - | - |" << Qt::endl;
            continue;
        }
        s << "| " << r.name << " | " << deltaCell(r.returned.virtualTotal) << " | "
          << deltaCell(r.returned.privateUsage) << " | " << deltaCell(r.returned.workingSet) << " | "
          << deltaCell(r.residual.virtualTotal) << " | " << deltaCell(r.residual.privateUsage) << " | "
          << deltaCell(r.residual.workingSet) << " | " << (r.afterReleaseTrimmed.trimmed ? deltaCell(r.reclaimable.workingSet) : QStringLiteral("未采集"))
          << " | " << r.residual.threadCount << " |" << Qt::endl;
    }
    s << Qt::endl;

    s << "### 各手段说明" << Qt::endl << Qt::endl;
    for (const scenario::StrategyResult &r : rep.strategies)
        s << "- **" << r.name << "**: " << r.description << Qt::endl;
    s << Qt::endl;

    s << "## 3. 反复创建/销毁的累积趋势" << Qt::endl << Qt::endl;
    s << "| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) | 释放后私有提交量 |" << Qt::endl;
    s << "| --- | --- | --- | --- | --- | --- |" << Qt::endl;
    for (const scenario::CycleResult &c : rep.cycles) {
        s << "| " << c.strategyKey << " | " << c.index << " | "
          << deltaCell(c.createCost.workingSet) << " | " << deltaCell(c.residual.workingSet)
          << " | " << deltaCell(c.residual.privateUsage) << " | " << mem::Probe::formatBytes(c.afterRelease.privateUsage) << " |" << Qt::endl;
    }
    s << Qt::endl;

    s << "## 4. 进程级内存" << Qt::endl << Qt::endl;
    s << "| 指标 | 进程开始 | 进程结束 | 差值 |" << Qt::endl;
    s << "| --- | --- | --- | --- |" << Qt::endl;
    s << "| 虚拟内存 | " << mem::Probe::formatBytes(rep.processStart.virtualTotal) << " | "
      << mem::Probe::formatBytes(rep.processEnd.virtualTotal) << " | "
      << deltaCell(static_cast<qint64>(rep.processEnd.virtualTotal)
                  - static_cast<qint64>(rep.processStart.virtualTotal)) << " |" << Qt::endl;
    s << "| 提交量 | " << mem::Probe::formatBytes(rep.processStart.privateUsage) << " | "
      << mem::Probe::formatBytes(rep.processEnd.privateUsage) << " | "
      << deltaCell(static_cast<qint64>(rep.processEnd.privateUsage)
                  - static_cast<qint64>(rep.processStart.privateUsage)) << " |" << Qt::endl;
    s << "| 工作集 | " << mem::Probe::formatBytes(rep.processStart.workingSet) << " | "
      << mem::Probe::formatBytes(rep.processEnd.workingSet) << " | "
      << deltaCell(static_cast<qint64>(rep.processEnd.workingSet)
                  - static_cast<qint64>(rep.processStart.workingSet)) << " |" << Qt::endl;
    s << "| 句柄数 | " << rep.processStart.handleCount << " | " << rep.processEnd.handleCount
      << " | " << (static_cast<qint64>(rep.processEnd.handleCount)
                  - static_cast<qint64>(rep.processStart.handleCount)) << " |" << Qt::endl;
    s << "| 线程数 | " << rep.processStart.threadCount << " | " << rep.processEnd.threadCount
      << " | " << (static_cast<qint64>(rep.processEnd.threadCount)
                  - static_cast<qint64>(rep.processStart.threadCount)) << " |" << Qt::endl;
    s << Qt::endl;

    return md;
}

bool writeMarkdown(const QString &path, const scenario::RunReport &rep)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    const QString md = buildMarkdown(rep);
    file.write(md.toUtf8());
    return file.commit();
}

} // namespace report
