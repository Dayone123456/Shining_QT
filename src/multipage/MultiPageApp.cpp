#include "MultiPageApp.h"

#include "MemoryProbe.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickView>
#include <QQuickWindow>
#include <QTextStream>

namespace {

QString pageFileName(const QString &pageName)
{
    static const QHash<QString, QString> kMap = {
        {QStringLiteral("home"), QStringLiteral("PageHome.qml")},
        {QStringLiteral("list"), QStringLiteral("PageList.qml")},
        {QStringLiteral("gallery"), QStringLiteral("PageGallery.qml")},
        {QStringLiteral("heavy"), QStringLiteral("PageHeavy.qml")},
    };
    return kMap.value(pageName, QStringLiteral("PageHome.qml"));
}

// 造一段"很重"的 QML 组件: 编译后会把数组留在引擎的组件缓存里
QString generateHeavyComponent(int index)
{
    QString text = QStringLiteral("import QtQuick\nItem {\n    property int tag: %1\n    property var payload: [")
                   .arg(index);
    text.reserve(text.size() + 240000);
    for (int i = 0; i < 20000; ++i) {
        text += QStringLiteral("%1,").arg(static_cast<double>(i) * 1.5);
    }
    text += QStringLiteral("]\n}\n");
    return text;
}

} // namespace

MultiPageApp::MultiPageApp(QQmlEngine *engine, QObject *parent)
    : QObject(parent)
    , m_engine(engine)
{
    connect(&m_timer, &QTimer::timeout, this, &MultiPageApp::runNextStep);
}

MultiPageApp::~MultiPageApp()
{
    // 故意不清理泄漏容器 —— 它们就是被测对象
    m_leakedViews.clear();
}

void MultiPageApp::setOptions(const Options &options)
{
    m_options = options;
}

QUrl MultiPageApp::pageUrl(const QString &pageName) const
{
    return QUrl(QStringLiteral("qrc:/src/multipage/qml/") + pageFileName(pageName));
}

void MultiPageApp::attach(QObject *stack, QObject *window)
{
    m_stack = stack;
    m_window = qobject_cast<QQuickWindow *>(window);
}

QQmlComponent *MultiPageApp::componentFor(const QString &pageName)
{
    // 正常做法: 组件只编译一次并复用
    if (m_options.leakMode != QLatin1String("component")) {
        for (QQmlComponent *c : m_leakedComponents) {
            if (c->url().fileName() == pageFileName(pageName))
                return c;
        }
    }
    QQmlComponent *comp = new QQmlComponent(m_engine, pageUrl(pageName), this);
    m_componentCache << pageName;
    return comp;
}

void MultiPageApp::navigate(const QString &pageName)
{
    if (!m_stack) {
        qWarning("[multipage] StackView 还没接上");
        return;
    }
    QQmlComponent *comp = nullptr;
    if (m_options.leakMode == QLatin1String("component")) {
        // 泄漏模式: 每次都新建组件且不缓存
        comp = new QQmlComponent(m_engine, pageUrl(pageName), this);
    } else {
        for (QQmlComponent *c : m_leakedComponents) {
            if (c->url().fileName() == pageFileName(pageName)) {
                comp = c;
                break;
            }
        }
        if (!comp) {
            comp = new QQmlComponent(m_engine, pageUrl(pageName), this);
            m_leakedComponents.append(comp);
        }
    }
    if (!comp || comp->isError()) {
        qWarning("[multipage] 组件创建失败: %s",
                 comp ? qPrintable(comp->errorString()) : "null");
        return;
    }
    QObject *item = comp->create();
    if (!item) {
        qWarning("[multipage] 实例化失败");
        return;
    }
    // 页面切换: 栈里只保留当前页, 旧页会被销毁 (正常路径)
    QMetaObject::invokeMethod(m_stack, "push", Q_ARG(QObject *, item));

    if (m_window)
        m_window->grabWindow();   // 触发一次真实渲染, 让场景图资源落地
}

void MultiPageApp::applyLeak()
{
    const QString &mode = m_options.leakMode;
    if (mode == QLatin1String("image")) {
        // 每次泄漏一张 4096x4096 的 ARGB 位图 = 64 MB
        QImage *img = new QImage(4096, 4096, QImage::Format_ARGB32);
        img->fill(Qt::darkBlue);
        m_leakedImages.append(img);
    } else if (mode == QLatin1String("component")) {
        // 每次新建一个重组件并且永不释放 -> 引擎组件缓存膨胀
        QQmlComponent *comp = new QQmlComponent(m_engine);
        comp->setData(generateHeavyComponent(m_step).toUtf8(), QUrl());
        m_leakedComponents.append(comp);
    } else if (mode == QLatin1String("object")) {
        // 每次实例化一个页面对象但不显示 -> QML 对象树泄漏
        QQmlComponent *comp = new QQmlComponent(m_engine, pageUrl(QStringLiteral("heavy")), this);
        QObject *obj = comp->create();
        if (obj)
            m_leakedObjects.append(obj);
    } else if (mode == QLatin1String("window")) {
        // 每次开一个自带私有引擎的 QQuickView -> 每页一个引擎
        QQuickView *view = new QQuickView(m_engine, nullptr);
        view->setSource(pageUrl(QStringLiteral("heavy")));
        view->resize(640, 480);
        view->grabWindow();
        m_leakedViews.append(view);
    }
}

void MultiPageApp::sampleMemory(const QString &label)
{
    const mem::Snapshot snap = mem::Probe::take(label, false);
    QJsonObject obj;
    obj["label"] = label;
    obj["time"] = snap.time.toString(Qt::ISODate);
    obj["commit"] = static_cast<qint64>(snap.privateUsage);
    obj["workingSet"] = static_cast<qint64>(snap.workingSet);
    obj["virtual"] = static_cast<qint64>(snap.virtualTotal);
    obj["privateCommit"] = static_cast<qint64>(snap.privateCommit);
    obj["imageCommit"] = static_cast<qint64>(snap.imageCommit);
    obj["mappedCommit"] = static_cast<qint64>(snap.mappedCommit);
    obj["reserved"] = static_cast<qint64>(snap.reservedTotal);
    obj["regions"] = static_cast<qint64>(snap.regionCount);
    obj["handles"] = static_cast<qint64>(snap.handleCount);
    obj["threads"] = static_cast<qint64>(snap.threadCount);
    m_samples.append({label, obj});

    QTextStream out(stdout);
    out << "[multipage][" << label << "]"
        << " commit=" << mem::Probe::formatBytes(snap.privateUsage)
        << " ws=" << mem::Probe::formatBytes(snap.workingSet)
        << " virt=" << mem::Probe::formatBytes(snap.virtualTotal)
        << " private=" << mem::Probe::formatBytes(snap.privateCommit)
        << " regions=" << snap.regionCount
        << Qt::endl;
}

void MultiPageApp::runNextStep()
{
    if (m_step >= m_options.script.size()) {
        m_timer.stop();
        if (!m_finished) {
            m_finished = true;
            sampleMemory(QStringLiteral("final"));
            writeReport();
            emit scriptFinished();
        }
        return;
    }

    const QString page = m_options.script.at(m_step);
    sampleMemory(QStringLiteral("before:") + page);
    navigate(page);
    applyLeak();
    sampleMemory(QStringLiteral("after:") + page);

    ++m_step;
    emit stepFinished(page, m_step);
}

void MultiPageApp::startScript()
{
    if (m_options.script.isEmpty())
        m_options.script = QStringList{QStringLiteral("home"), QStringLiteral("list"),
                                      QStringLiteral("gallery"), QStringLiteral("home")};
    sampleMemory(QStringLiteral("baseline"));
    m_timer.start(m_options.intervalMs);
}

void MultiPageApp::writeReport()
{
    if (m_options.reportPath.isEmpty())
        return;
    QJsonArray arr;
    for (const auto &pair : m_samples)
        arr.append(pair.second);
    QJsonObject root;
    root["schema"] = QStringLiteral("multipage/1");
    root["leakMode"] = m_options.leakMode;
    root["script"] = QJsonArray::fromStringList(m_options.script);
    root["samples"] = arr;

    QFile file(m_options.reportPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        qWarning("[multipage] 无法写入报告 %s", qPrintable(m_options.reportPath));
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    file.close();
    QTextStream out(stdout);
    out << "[multipage] 报告已写入 " << m_options.reportPath << Qt::endl;
}
