#include "gui_window.h"
#include "options.h"
#include "scenarios.h"
#include "test_report.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QTimer>

#include <windows.h>
#include <cstdio>

namespace {

/// 必须在 QApplication 构造之前生效: 从命令行里先把 -platform 抠出来。
/// 带了 --gui 却没有显式指定平台时, 默认用 windows (要给人看真窗口)。
void applyPlatformFromArgs(int argc, char** argv)
{
    bool wantGui = false;
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg == QStringLiteral("-platform") && i + 1 < argc) {
            qputenv("QT_QPA_PLATFORM", QString::fromLocal8Bit(argv[i + 1]).toUtf8());
            return;
        }
        if (arg.startsWith(QStringLiteral("-platform="))) {
            qputenv("QT_QPA_PLATFORM", arg.mid(QStringLiteral("-platform=").size()).toUtf8());
            return;
        }
        if (arg == QStringLiteral("--gui") || arg == QStringLiteral("-gui")) {
            wantGui = true;
        }
    }
    if (wantGui) {
        qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("windows"));
    }
}

} // namespace

int main(int argc, char** argv)
{
    // 控制台按 UTF-8 输出, 免得中文变成乱码
    ::SetConsoleOutputCP(CP_UTF8);
    applyPlatformFromArgs(argc, argv);

    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("dll_test_host"));

    uitest::Options options;
    QString error;
    if (!uitest::parseOptions(QCoreApplication::arguments(), options, error)) {
        std::fprintf(stderr, "参数错误: %s\n", error.toUtf8().constData());
        return 2;
    }

    if (options.listOnly) {
        std::printf("可用场景:\n");
        for (const QString& s : uitest::ScenarioRunner::scenarioNames()) {
            std::printf("  - %s\n", s.toUtf8().constData());
        }
        return 0;
    }

    // ---- GUI 交互演示模式 ----
    if (options.gui) {
        uitest::HostWindow window(options.pluginDir);
        window.show();
        window.loadPlugins();   // 自动加载, 一打开就能看到两个插件的界面

        if (options.guiAuto) {
            // 自动演示脚本: 让"违规卸载被拒"和"真正卸载"两个状态都能被看到
            QTimer::singleShot(2500, &app, [&window] { window.tryUnsafeUnload(); });
            QTimer::singleShot(5500, &app, [&window] { window.unloadPlugins(); });
            QTimer::singleShot(8500, &app, [&window] { window.loadPlugins(); });
            QTimer::singleShot(11500, &app, [&window] { window.unloadPlugins(); });
        }
        if (options.guiSeconds > 0) {
            QTimer::singleShot(options.guiSeconds * 1000, &app, [&window] {
                window.close();
            });
        }
        std::printf("GUI 演示已启动 (平台=%s, %d 秒后自动关闭)\n",
                    qgetenv("QT_QPA_PLATFORM").constData(), options.guiSeconds);
        std::fflush(stdout);
        return app.exec();
    }

    QStringList scenarios = options.scenarios;
    if (scenarios.isEmpty()) {
        scenarios = uitest::ScenarioRunner::scenarioNames();
    }

    std::printf("插件目录 : %s\n", options.pluginDir.toUtf8().constData());
    std::printf("执行场景 : %s\n", scenarios.join(QStringLiteral(", ")).toUtf8().constData());

    uitest::ScenarioRunner::Context ctx;
    ctx.pluginDir  = options.pluginDir;
    ctx.iterations = options.iterations;
    ctx.verbose    = options.verbose;

    uitest::TestReport report;
    for (const QString& name : scenarios) {
        uitest::ScenarioResult r = uitest::ScenarioRunner::run(name, ctx);
        report.add(r);
    }

    report.printToConsole();

    if (!options.reportDir.isEmpty()) {
        QDir().mkpath(options.reportDir);
        const QString jsonPath = QDir(options.reportDir).filePath(QStringLiteral("dll-load-unload.json"));
        const QString mdPath   = QDir(options.reportDir).filePath(QStringLiteral("dll-load-unload.md"));
        const bool jsonOk = report.writeJson(jsonPath);
        const bool mdOk   = report.writeMarkdown(mdPath);
        std::printf("\n报告: %s\n      %s\n",
                    jsonOk ? jsonPath.toUtf8().constData() : "JSON 写入失败",
                    mdOk ? mdPath.toUtf8().constData() : "Markdown 写入失败");
    }

    return report.allPassed() ? 0 : 1;
}
