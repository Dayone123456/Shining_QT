#include "options.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFileInfo>

namespace uitest {

bool parseOptions(const QStringList& args, Options& out, QString& error)
{
    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Qt UI DLL 动态加载 / 卸载 生命周期测试宿主"));
    parser.addHelpOption();

    const QCommandLineOption optScenario(
        {QStringLiteral("s"), QStringLiteral("scenario")},
        QStringLiteral("要执行的场景, 可重复指定; 缺省执行全部"),
        QStringLiteral("name"));
    const QCommandLineOption optIterations(
        {QStringLiteral("n"), QStringLiteral("iterations")},
        QStringLiteral("循环类场景的迭代次数 (默认 20)"), QStringLiteral("count"));
    const QCommandLineOption optPluginDir(
        QStringLiteral("plugin-dir"),
        QStringLiteral("插件目录 (默认 <exe 目录>/plugins)"), QStringLiteral("dir"));
    const QCommandLineOption optReportDir(
        QStringLiteral("report-dir"),
        QStringLiteral("报告输出目录 (JSON + Markdown)"), QStringLiteral("dir"));
    const QCommandLineOption optPlatform(
        QStringLiteral("platform"),
        QStringLiteral("Qt 平台插件 (offscreen / windows / minimal, 默认 offscreen)"),
        QStringLiteral("name"));
    const QCommandLineOption optGui(
        QStringLiteral("gui"),
        QStringLiteral("显示真实窗口并进入事件循环"));
    const QCommandLineOption optVerbose(
        {QStringLiteral("v"), QStringLiteral("verbose")},
        QStringLiteral("输出更多细节"));
    const QCommandLineOption optGuiSeconds(
        QStringLiteral("gui-seconds"),
        QStringLiteral("GUI 模式自动关闭秒数 (0 = 等手动关闭)"), QStringLiteral("sec"));
    const QCommandLineOption optGuiAuto(
        QStringLiteral("gui-auto"),
        QStringLiteral("GUI 模式自动演示: 加载 -> 违规卸载 -> 真正卸载 -> 再加载"));
    const QCommandLineOption optList(
        {QStringLiteral("l"), QStringLiteral("list")},
        QStringLiteral("列出所有可用场景后退出"));

    parser.addOption(optScenario);
    parser.addOption(optIterations);
    parser.addOption(optPluginDir);
    parser.addOption(optReportDir);
    parser.addOption(optPlatform);
    parser.addOption(optGui);
    parser.addOption(optGuiSeconds);
    parser.addOption(optGuiAuto);
    parser.addOption(optVerbose);
    parser.addOption(optList);

    if (!parser.parse(args)) {
        error = parser.errorText();
        return false;
    }

    out.scenarios   = parser.values(optScenario);
    out.iterations  = parser.isSet(optIterations) ? parser.value(optIterations).toInt() : 20;
    out.pluginDir   = parser.value(optPluginDir);
    out.reportDir   = parser.value(optReportDir);
    out.platform    = parser.isSet(optPlatform) ? parser.value(optPlatform) : QStringLiteral("offscreen");
    out.gui         = parser.isSet(optGui);
    out.guiSeconds  = parser.isSet(optGuiSeconds) ? parser.value(optGuiSeconds).toInt() : 0;
    out.guiAuto     = parser.isSet(optGuiAuto);
    out.verbose     = parser.isSet(optVerbose);
    out.listOnly    = parser.isSet(optList);

    if (out.iterations < 1) {
        error = QStringLiteral("--iterations 必须 >= 1");
        return false;
    }
    if (out.pluginDir.isEmpty()) {
        out.pluginDir = QFileInfo(QStringLiteral("%1/plugins").arg(QCoreApplication::applicationDirPath()))
                            .absoluteFilePath();
    }
    return true;
}

} // namespace uitest
