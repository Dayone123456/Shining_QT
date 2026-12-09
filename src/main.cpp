#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMutex>
#include <QMutexLocker>
#include <QTextStream>
#include <QThread>

#include "MemoryProbe.h"
#include "PageScenario.h"
#include "ReportWriter.h"
#include "StrategyWorkers.h"

// ---------------------------------------------------------------------------
// 日志探针: 给每一条 Qt 日志都打上"当前内存状态"标签,
// 这样可以把 Qt 自己的日志 (scenegraph / rhi / qml) 与内存变化对齐。
// ---------------------------------------------------------------------------
namespace {

QMutex g_logMutex;
QString g_phase = QStringLiteral("init");
mem::Snapshot g_probeSnapshot;
QElapsedTimer g_probeTimer;
bool g_probeEnabled = true;

const char *levelName(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg:    return "DEBUG";
    case QtInfoMsg:     return "INFO";
    case QtWarningMsg:  return "WARN";
    case QtCriticalMsg: return "CRIT";
    case QtFatalMsg:    return "FATAL";
    }
    return "?";
}

void probeMessageHandler(QtMsgType type, const QMessageLogContext &, const QString &msg)
{
    QMutexLocker locker(&g_logMutex);
    if (g_probeEnabled) {
        if (!g_probeTimer.isValid() || g_probeTimer.elapsed() > 250) {
            g_probeSnapshot = mem::Probe::take(QStringLiteral("probe"), false);
            g_probeTimer.start();
        }
    }
    QTextStream out(stdout);
    out << "[" << g_phase << "][" << levelName(type) << "]";
    if (g_probeEnabled)
        out << " ws=" << mem::Probe::formatBytes(g_probeSnapshot.workingSet)
            << " commit=" << mem::Probe::formatBytes(g_probeSnapshot.privateUsage)
            << " virt=" << mem::Probe::formatBytes(g_probeSnapshot.virtualTotal);
    out << " | " << msg << Qt::endl;
}

} // namespace

int main(int argc, char *argv[])
{
    SetConsoleOutputCP(CP_UTF8);

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("QML 页面内存占用测试工具: 测量 QML 页面创建时的虚拟内存/工作内存开销, "
                       "以及页面释放后内存是否归还。"));
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption optPlatform(QStringList() << QStringLiteral("platform"),
        QStringLiteral("QT_QPA_PLATFORM: windows | offscreen"), QStringLiteral("platform"), QStringLiteral("offscreen"));
    const QCommandLineOption optRhi(QStringList() << QStringLiteral("rhi"),
        QStringLiteral("QSG_RHI_BACKEND: software | d3d11 | d3d12 | vulkan"),
        QStringLiteral("backend"), QStringLiteral("software"));
    const QCommandLineOption optLoop(QStringList() << QStringLiteral("render-loop"),
        QStringLiteral("QSG_RENDER_LOOP: basic | threaded"), QStringLiteral("loop"), QStringLiteral("basic"));
    const QCommandLineOption optKind(QStringList() << QStringLiteral("kind"),
        QStringLiteral("页面模型: view | engine | component"), QStringLiteral("kind"), QStringLiteral("view"));
    const QCommandLineOption optQml(QStringList() << QStringLiteral("qml"),
        QStringLiteral("要测试的 QML 文件路径 (默认为内置测试页面)"), QStringLiteral("path"));
    const QCommandLineOption optWarmup(QStringList() << QStringLiteral("warmup"),
        QStringLiteral("预热轮次 (消化一次性开销)"), QStringLiteral("count"), QStringLiteral("1"));
    const QCommandLineOption optCycles(QStringList() << QStringLiteral("cycles"),
        QStringLiteral("循环测试轮次"), QStringLiteral("count"), QStringLiteral("3"));
    const QCommandLineOption optSettle(QStringList() << QStringLiteral("settle-ms"),
        QStringLiteral("每个阶段之间的静默时间 (毫秒)"), QStringLiteral("ms"), QStringLiteral("200"));
    const QCommandLineOption optJson(QStringList() << QStringLiteral("json"),
        QStringLiteral("JSON 结果输出路径"), QStringLiteral("path"));
    const QCommandLineOption optMarkdown(QStringList() << QStringLiteral("markdown"),
        QStringLiteral("Markdown 结果输出路径"), QStringLiteral("path"));
    const QCommandLineOption optNoProbe(QStringList() << QStringLiteral("no-probe-log"),
        QStringLiteral("关闭日志探针 (不附加内存状态)"));
    const QCommandLineOption optShowWindow(QStringList() << QStringLiteral("show-window"),
        QStringLiteral("让测量窗口真正显示在桌面上 (默认离屏渲染, 避免测量时窗口反复闪烁)"));

    QCommandLineOption strategy("strategy", "单独测量指定释放策略", "key");
    QCommandLineOption control("control", "预热后执行空操作采样对照");
    QCommandLineOption trimBaseline("trim-baseline", "测量强制裁剪后的页面恢复成本");
    QCommandLineOption gpu("gpu-memory", "对可查询的 DXGI 硬件适配器汇总节点 0 的 local/non-local 进程用量，各段独立统计并报告成功数");
    QCommandLineOption regions("regions", "采集释放前后的地址区间明细用于比对");
    QCommandLineOption workerTimeout("worker-timeout-sec", "每个测量子进程的超时秒数", "seconds", "300");
    parser.addOption(workerTimeout);
    parser.addOption(regions);
    parser.addOption(gpu);
    parser.addOption(strategy);
    parser.addOption(control);
    parser.addOption(trimBaseline);
    parser.addOption(optPlatform);
    parser.addOption(optRhi);
    parser.addOption(optLoop);
    parser.addOption(optKind);
    parser.addOption(optQml);
    parser.addOption(optWarmup);
    parser.addOption(optCycles);
    parser.addOption(optSettle);
    parser.addOption(optJson);
    parser.addOption(optMarkdown);
    parser.addOption(optNoProbe);
    parser.addOption(optShowWindow);
    // 注意: 必须在这里手动收集参数, 因为 QGuiApplication 还没创建,
    // 而 QCoreApplication::arguments() 在没有实例时返回空列表。
    QStringList cliArgs;
    cliArgs.reserve(argc);
    for (int i = 0; i < argc; ++i)
        cliArgs.append(QString::fromLocal8Bit(argv[i]));
    parser.process(cliArgs);

    // 必须在 QGuiApplication 构造之前设置
    qputenv("QT_QPA_PLATFORM", parser.value(optPlatform).toLocal8Bit());
    if (parser.value(optRhi) == QStringLiteral("software"))
        qputenv("QT_QUICK_BACKEND", "software");
    qputenv("QSG_RHI_BACKEND", parser.value(optRhi).toLocal8Bit());
    qputenv("QSG_RENDER_LOOP", parser.value(optLoop).toLocal8Bit());
    qputenv("QT_LOGGING_RULES",
            "qt.scenegraph.general=true;qt.rhi.*=true;qt.quick.window*=true");

    scenario::PageKind pageKind;
    const QString kind = parser.value(optKind);
    if (kind == QStringLiteral("engine"))
        pageKind = scenario::PageKind::Engine;
    else if (kind == QStringLiteral("component"))
        pageKind = scenario::PageKind::Component;
    else
        pageKind = scenario::PageKind::View;

    if (!parser.isSet(strategy)) {
        QCoreApplication coordinator(argc, argv);
        bool ok = false;
        const int timeout = parser.value(workerTimeout).toInt(&ok);
        if (!ok || timeout < 1 || timeout > 2147483) {
            QTextStream(stderr) << "worker-timeout-sec 超出范围" << Qt::endl;
            return 2;
        }
        return runStrategyWorkers(cliArgs.mid(1), parser.value(optJson), parser.value(optMarkdown),
                                  parser.isSet(control), pageKind, timeout * 1000);
    }
    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("qml_memory_test"));

    if (parser.isSet(gpu))
        mem::Probe::enableGpuSampling();
    g_probeEnabled = !parser.isSet(optNoProbe);
    qInstallMessageHandler(probeMessageHandler);

    // ---- 解析参数 ----
    scenario::Options opts;
    opts.trimBaseline = parser.isSet(trimBaseline);
    opts.regions = parser.isSet(regions);
    opts.control = parser.isSet(control);
    bool knownStrategy = false;
    for (auto candidate : scenario::allStrategies()) {
        if (scenario::strategyKey(candidate) == parser.value(strategy)) {
            opts.strategy = candidate;
            knownStrategy = true;
            break;
        }
    }
    if (!knownStrategy) {
        QTextStream(stderr) << "未知释放策略: " << parser.value(strategy) << Qt::endl;
        return 2;
    }
    opts.kind = pageKind;
    const QString qmlArg = parser.value(optQml);
    if (!qmlArg.isEmpty()) {
        QFileInfo fi(qmlArg);
        opts.pageUrl = fi.isAbsolute() ? QUrl::fromLocalFile(fi.absoluteFilePath())
                                       : QUrl::fromLocalFile(QDir::current().absoluteFilePath(qmlArg));
    } else {
        opts.pageUrl = QUrl(QStringLiteral("qrc:/qml/MemoryTestItem.qml"));
    }

    opts.warmupCycles = qMax(0, parser.value(optWarmup).toInt());
    opts.measureCycles = qMax(1, parser.value(optCycles).toInt());
    opts.settleMs = qMax(0, parser.value(optSettle).toInt());
    // 默认离屏渲染: 测量时反复创建/销毁 25 个窗口, 显示在桌面上会一直闪。
    opts.headless = !parser.isSet(optShowWindow);

    scenario::RunReport rep;

    QTextStream out(stdout);
    out << "=== QML 页面内存测试 ===" << Qt::endl;
    out << "平台=" << parser.value(optPlatform) << "  RHI=" << parser.value(optRhi)
        << "  渲染循环=" << parser.value(optLoop) << Qt::endl;
    out << "页面模型=" << scenario::pageKindName(opts.kind)
        << "  QML=" << opts.pageUrl.toString() << Qt::endl;
    out << Qt::endl;

    g_phase = QStringLiteral("measure");
    rep = scenario::run(opts);
    // run() 会返回一个新的报告对象, 平台信息要在之后补上
    rep.platform = parser.value(optPlatform);
    rep.rhiBackend = parser.value(optRhi);
    rep.renderLoop = parser.value(optLoop);

    g_phase = QStringLiteral("report");
    const QString jsonPath = parser.value(optJson);
    const QString mdPath = parser.value(optMarkdown);
    if (!jsonPath.isEmpty() && !report::writeJson(jsonPath, rep))
        return 2;
    if (!mdPath.isEmpty() && !report::writeMarkdown(mdPath, rep))
        return 2;

    // ---- 控制台摘要 ----
    g_phase = QStringLiteral("summary");
    out << Qt::endl << "=== 摘要 ===" << Qt::endl;
    for (const scenario::StrategyResult &r : rep.strategies) {
        if (!r.supported) {
            out << r.key << ": 不支持 (" << r.note << ")" << Qt::endl;
            continue;
        }
        out << r.key << Qt::endl;
        out << "    创建成本: 虚拟 " << mem::Probe::formatDelta(r.createCost.virtualTotal)
            << " | 提交 " << mem::Probe::formatDelta(r.createCost.privateUsage)
            << " | 工作集 " << mem::Probe::formatDelta(r.createCost.workingSet) << Qt::endl;
        out << "    释放归还: 虚拟 " << mem::Probe::formatDelta(r.returned.virtualTotal)
            << " | 提交 " << mem::Probe::formatDelta(r.returned.privateUsage)
            << " | 工作集 " << mem::Probe::formatDelta(r.returned.workingSet) << Qt::endl;
        out << "    释放残留: 虚拟 " << mem::Probe::formatDelta(r.residual.virtualTotal)
            << " | 提交 " << mem::Probe::formatDelta(r.residual.privateUsage)
            << " | 工作集 " << mem::Probe::formatDelta(r.residual.workingSet) << Qt::endl;
    }
    out << Qt::endl;
    out << "进程总变化: 虚拟 "
        << mem::Probe::formatDelta(static_cast<qint64>(rep.processEnd.virtualTotal)
                                   - static_cast<qint64>(rep.processStart.virtualTotal))
        << " | 提交 "
        << mem::Probe::formatDelta(static_cast<qint64>(rep.processEnd.privateUsage)
                                   - static_cast<qint64>(rep.processStart.privateUsage))
        << " | 工作集 "
        << mem::Probe::formatDelta(static_cast<qint64>(rep.processEnd.workingSet)
                                   - static_cast<qint64>(rep.processStart.workingSet))
        << Qt::endl;

    if (!jsonPath.isEmpty())
        out << "JSON: " << QFileInfo(jsonPath).absoluteFilePath() << Qt::endl;
    if (!mdPath.isEmpty())
        out << "Markdown: " << QFileInfo(mdPath).absoluteFilePath() << Qt::endl;

    return rep.measurementFailed ? 1 : 0;
}
