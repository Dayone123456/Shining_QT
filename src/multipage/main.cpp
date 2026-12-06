#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <dbghelp.h>

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlError>
#include <QQuickWindow>
#include <QTextStream>
#include <QTimer>

#include "MultiPageApp.h"
#include "memtrack.h"

// ---------------------------------------------------------------------------
// 崩溃捕获: 任何未处理异常都把代码、地址和调用栈打出来, 避免"进程静默消失"
// ---------------------------------------------------------------------------
namespace {

// 崩溃点定位: 输出 "模块名+0x偏移"。符号化放在事后用 symaddr 工具做,
// 因为崩溃现场里 DbgHelp 往往已经不可用了。
void describeAddress(uint64_t address)
{
    HMODULE module = nullptr;
    wchar_t modulePath[MAX_PATH * 2] = L"?";
    uint64_t base = 0;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                            | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(address), &module)) {
        base = reinterpret_cast<uint64_t>(module);
        if (!GetModuleFileNameW(module, modulePath, MAX_PATH * 2))
            modulePath[0] = L'?';
    }
    char narrowPath[MAX_PATH * 2] = "?";
    WideCharToMultiByte(CP_UTF8, 0, modulePath, -1, narrowPath, MAX_PATH * 2, nullptr, nullptr);
    const char *slash = strrchr(narrowPath, '\\');
    const char *slash2 = strrchr(narrowPath, '/');
    const char *name = slash2 ? slash2 : slash;
    fprintf(stderr, "[crash]   %p  %s+0x%llX  (%s)\n", (void *)address,
            name ? name + 1 : narrowPath,
            static_cast<unsigned long long>(address - base), narrowPath);
}

LONG WINAPI crashFilter(EXCEPTION_POINTERS *info)
{
    if (info && info->ExceptionRecord) {
        const EXCEPTION_RECORD &rec = *info->ExceptionRecord;
        fprintf(stderr, "[crash] code=0x%08X address=%p\n",
                rec.ExceptionCode, rec.ExceptionAddress);
        describeAddress(reinterpret_cast<uint64_t>(rec.ExceptionAddress));
        void *frames[24];
        const USHORT count = CaptureStackBackTrace(0, 24, frames, nullptr);
        for (USHORT i = 0; i < count; ++i) {
            fprintf(stderr, "[crash]   frame[%u] = %p\n", i, frames[i]);
            if (i < 6)
                describeAddress(reinterpret_cast<uint64_t>(frames[i]));
        }
        fflush(stderr);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

int main(int argc, char *argv[])
{
    SetConsoleOutputCP(CP_UTF8);
    SetUnhandledExceptionFilter(crashFilter);

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("多页面 QML 应用内存行为 harness: "
                       "用已知泄漏点验证 Windows 内存定位工具链 (memvad / memtrack)。"));
    parser.addHelpOption();

    const QCommandLineOption optScript(QStringList() << QStringLiteral("script"),
        QStringLiteral("页面访问序列, 逗号分隔 (home/list/gallery/heavy)"),
        QStringLiteral("seq"), QStringLiteral("home,list,gallery,heavy,list,gallery"));
    const QCommandLineOption optInterval(QStringList() << QStringLiteral("interval-ms"),
        QStringLiteral("每步间隔 (毫秒)"), QStringLiteral("ms"), QStringLiteral("500"));
    const QCommandLineOption optLeak(QStringList() << QStringLiteral("leak-mode"),
        QStringLiteral("none | image | component | object | window"),
        QStringLiteral("mode"), QStringLiteral("none"));
    const QCommandLineOption optJson(QStringList() << QStringLiteral("json"),
        QStringLiteral("JSON 报告输出路径"), QStringLiteral("path"));
    const QCommandLineOption optPlatform(QStringList() << QStringLiteral("platform"),
        QStringLiteral("QT_QPA_PLATFORM: windows | offscreen"), QStringLiteral("offscreen"));
    const QCommandLineOption optRhi(QStringList() << QStringLiteral("rhi"),
        QStringLiteral("QSG_RHI_BACKEND: software | d3d11"), QStringLiteral("software"));
    const QCommandLineOption optShowWindow(QStringList() << QStringLiteral("show-window"),
        QStringLiteral("真实显示窗口 (默认离屏)"));
    const QCommandLineOption optAllocTrace(QStringList() << QStringLiteral("alloc-trace"),
        QStringLiteral("开启 memtrack 分配归因"));
    const QCommandLineOption optAllocOut(QStringList() << QStringLiteral("alloc-out"),
        QStringLiteral("memtrack 报告输出路径"), QStringLiteral("path"),
        QStringLiteral("memtrack-harness.json"));
    const QCommandLineOption optAllocMin(QStringList() << QStringLiteral("alloc-min-bytes"),
        QStringLiteral("memtrack 记录阈值 (字节)"), QStringLiteral("bytes"),
        QStringLiteral("1048576"));
    const QCommandLineOption optLeakRandom(QStringList() << QStringLiteral("leak-random"),
        QStringLiteral("盲测模式: 用随机种子决定泄漏签名与量级 (>=0 启用)"),
        QStringLiteral("seed"), QStringLiteral("-1"));
    const QCommandLineOption optGroundTruth(QStringList() << QStringLiteral("ground-truth-out"),
        QStringLiteral("盲测真值输出路径 (工具链不得读取)"), QStringLiteral("path"));

    parser.addOption(optScript);
    parser.addOption(optInterval);
    parser.addOption(optLeak);
    parser.addOption(optJson);
    parser.addOption(optPlatform);
    parser.addOption(optRhi);
    parser.addOption(optShowWindow);
    parser.addOption(optAllocTrace);
    parser.addOption(optAllocOut);
    parser.addOption(optAllocMin);
    parser.addOption(optLeakRandom);
    parser.addOption(optGroundTruth);

    QStringList cliArgs;
    cliArgs.reserve(argc);
    for (int i = 0; i < argc; ++i)
        cliArgs.append(QString::fromLocal8Bit(argv[i]));
    parser.process(cliArgs);

    qputenv("QT_QPA_PLATFORM", parser.value(optPlatform).toLocal8Bit());
    qputenv("QSG_RHI_BACKEND", parser.value(optRhi).toLocal8Bit());
    qputenv("QSG_RENDER_LOOP", "basic");

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("multipage_harness"));

    if (parser.isSet(optAllocTrace)) {
        memtrack::Options opt;
        opt.minBytes = parser.value(optAllocMin).toULongLong();
        opt.outputPath = parser.value(optAllocOut).toStdString();
        opt.flushIntervalSec = 5;
        const QByteArray flushEnv = qgetenv("MEMTRACK_FLUSH_SEC");
        if (!flushEnv.isEmpty())
            opt.flushIntervalSec = atoi(flushEnv.constData());
        fprintf(stderr, "[multipage] 准备启动 memtrack\n");
        fflush(stderr);
        if (memtrack::start(opt))
            fprintf(stderr, "[multipage] memtrack 已开启, 阈值 %llu 字节\n",
                    (unsigned long long)opt.minBytes);
        else
            fprintf(stderr, "[multipage] memtrack 启动失败\n");
        fflush(stderr);
    }

    QQmlApplicationEngine engine;
    MultiPageApp harness(&engine);

    if (parser.isSet(optLeakRandom) && parser.isSet(optLeak)) {
        fprintf(stderr, "[multipage] --leak-random 与 --leak-mode 不能同时使用\n");
        return 2;
    }
    const int randomSeed = parser.value(optLeakRandom).toInt();
    if (parser.isSet(optLeakRandom) && randomSeed < 0) {
        fprintf(stderr, "[multipage] --leak-random 需要一个 >= 0 的种子\n");
        return 2;
    }

    MultiPageApp::Options opts;
    opts.script = parser.value(optScript).split(QLatin1Char(','), Qt::SkipEmptyParts);
    opts.intervalMs = qMax(1, parser.value(optInterval).toInt());
    opts.leakMode = parser.value(optLeak);
    opts.reportPath = parser.value(optJson);
    opts.randomSeed = randomSeed;
    opts.groundTruthPath = parser.value(optGroundTruth);
    harness.setOptions(opts);

    engine.rootContext()->setContextProperty("navigation", &harness);

    // 先用 QQmlComponent 探一次, 这样失败时能拿到具体的 QML 错误
    QTextStream diag(stdout);
    diag << "[multipage] 准备加载 QML" << Qt::endl;
    diag.flush();
    {
        QQmlComponent probe(&engine, QUrl(QStringLiteral("qrc:/src/multipage/qml/Main.qml")));
        if (probe.isError()) {
            for (const QQmlError &e : probe.errors())
                diag << "[multipage][QML 错误] " << e.toString() << Qt::endl;
        }
    }
    engine.load(QUrl(QStringLiteral("qrc:/src/multipage/qml/Main.qml")));
    diag << "[multipage] engine.load 后, 根对象数=" << engine.rootObjects().size() << Qt::endl;
    diag.flush();
    if (engine.rootObjects().isEmpty()) {
        diag << "[multipage] QML 加载失败" << Qt::endl;
        diag.flush();
        return 1;
    }

    QTimer::singleShot(300, &harness, &MultiPageApp::startScript);
    QObject::connect(&harness, &MultiPageApp::scriptFinished, &app, [&app]() {
        QTimer::singleShot(200, &app, &QGuiApplication::quit);
    });

    const int rc = app.exec();
    if (parser.isSet(optAllocTrace))
        memtrack::stop();
    return rc;
}
