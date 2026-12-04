// =============================================================================
//  错误顺序对照实验 (故意会崩溃)
//
//  这个程序演示: 如果跳过"先销毁插件 UI"这一步就直接卸载 DLL,
//  宿主再 delete 这个 QWidget 时, 虚函数表已经随着 DLL 一起被卸载了,
//  虚表指针指向已释放的内存 -> 访问冲突 (0xC0000005)。
//
//  它的作用是给宿主端的"卸载守卫"一个实证:
//  守卫拦下来的不是假想风险, 而是真实存在的崩溃。
//
//  本程序预期以非零退出码结束 (崩溃), 不参与 ctest 的通过判定,
//  由宿主场景 bad_order_demo_crashes 启动并检查退出码。
// =============================================================================
#include <plugin_interface.h>

#include <QApplication>
#include <QLibrary>
#include <QWidget>

#include <windows.h>
#include <cstdio>

namespace {

using CreatePluginFn = uitest::IUiPlugin* (UI_PLUGIN_CALL*)();

} // namespace

int main(int argc, char** argv)
{
    // 崩溃时不要弹系统的 "应用程序已停止工作" 对话框, 否则自动化流程会被卡住
    ::SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);

    QApplication app(argc, argv);

    const QString dllPath = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    if (dllPath.isEmpty()) {
        std::fprintf(stderr, "用法: bad_order_demo <ui_plugin_a.dll>\n");
        return 2;
    }

    QLibrary library(dllPath);
    if (!library.load()) {
        std::fprintf(stderr, "加载 DLL 失败: %s\n", library.errorString().toUtf8().constData());
        return 3;
    }

    auto createFn = reinterpret_cast<CreatePluginFn>(library.resolve("createUiPlugin"));
    if (!createFn) {
        std::fprintf(stderr, "找不到 createUiPlugin\n");
        return 4;
    }

    uitest::IUiPlugin* plugin = createFn();
    QWidget* ui = static_cast<QWidget*>(plugin->createUi(nullptr));
    std::printf("已创建插件 UI: %p\n", static_cast<void*>(ui));
    std::fflush(stdout);

    // === 错误顺序: UI 还没销毁就把 DLL 卸了 ===
    library.unload();
    std::printf("错误顺序: DLL 已卸载, 但 QWidget 对象还在 (虚表已失效)\n");
    std::fflush(stdout);

    // === 这里会跳进已经卸载的 DLL 代码段 -> 访问冲突 ===
    std::printf("现在 delete 这个 QWidget ...\n");
    std::fflush(stdout);
    delete ui;

    // 如果真能走到这里, 说明 DLL 并未被真正卸载 (比如还有别的引用计数)
    std::printf("没有崩溃: 说明 DLL 仍然被映射在进程里\n");
    std::fflush(stdout);
    return 0;
}
