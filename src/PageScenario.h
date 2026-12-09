#pragma once

#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

#include "MemoryProbe.h"

namespace scenario {

// 页面的三种典型创建方式
enum class PageKind {
    View,       // QQuickView + QML (独立 "QML 页面", 自带私有 QML 引擎)
    Engine,     // 常驻 QQmlEngine + QQmlComponent + QQuickWindow (应用内页面)
    Component   // QQmlComponent 直接实例化 QQuickItem (无窗口)
};

enum class ReleaseStrategy {
    DeleteImmediate,            // delete page;
    DeleteLaterDeferred,        // deleteLater() + sendPostedEvents(DeferredDelete)
    ReleaseResourcesThenDelete, // releaseResources() + delete
    ReleaseResourcesDeferred,   // releaseResources() + deleteLater() + DeferredDelete
    DeferredWithGc,             // DeferredDelete + JS GC + trimComponentCache
    DeferredWithGcAndTrim       // 上一步 + EmptyWorkingSet (强制回收物理页)
};

QString strategyKey(ReleaseStrategy s);
QString strategyName(ReleaseStrategy s);
QString strategyDescription(ReleaseStrategy s);
QVector<ReleaseStrategy> allStrategies();

QString pageKindName(PageKind k);
QString pageKindKey(PageKind k);

struct StrategyResult
{
    ReleaseStrategy strategy = ReleaseStrategy::DeleteImmediate;
    QString key;
    QString name;
    QString description;
    bool supported = true;
    QString note;

    mem::Snapshot base;         // 创建前基线
    mem::Snapshot afterCtor;    // 容器 (窗口/引擎) 构造完成
    mem::Snapshot afterCreate;  // QML 解析 + 对象树构建完成
    mem::Snapshot readback;     // 离屏截图仍存活时
    mem::Snapshot afterRender;  // 首帧渲染完成
    mem::Snapshot afterRelease; // 释放 + 静默期结束
    mem::Snapshot afterReleaseTrimmed; // 释放后再强制裁剪工作集

    mem::Delta ctorCost;   // afterCtor   - base
    mem::Delta qmlCost;    // afterCreate - afterCtor
    mem::Delta sgCost;     // afterRender - afterCreate
    mem::Delta createCost; // afterRender - base
    mem::Delta returned;   // afterRender - afterRelease  (>0 表示还给系统)
    mem::Delta residual;   // afterRelease - base        (残留)
    mem::Delta reclaimable; // afterReleaseTrimmed - afterRelease (还可被 OS 换出的)

    int vanishedRegions = -1;
};

struct CycleResult
{
    int index = 0;
    QString strategyKey;
    mem::Snapshot base;
    mem::Snapshot afterRender;
    mem::Snapshot afterRelease;
    mem::Delta createCost;
    mem::Delta residual;
};

struct RunReport
{
    QString platform;
    QString rhiBackend;
    QString renderLoop;
    QString pageSource;
    PageKind kind = PageKind::View;
    QStringList qmlWarnings;
    bool measurementFailed = false;
    bool headless = true;
    QStringList notes;
    QVector<StrategyResult> strategies;
    QVector<CycleResult> cycles;
    mem::Snapshot processStart;
    mem::Snapshot processEnd;
    // 常驻 QML 引擎的固定成本 (engine / component 场景才有):
    // 引擎 + 已加载的 QML 模块类型缓存, 在预热结束后采样。
    mem::Snapshot residentEngine;
    bool trimBaseline = false;
    bool control = false;
    int warmupCycles = 0;
    int measureCycles = 0;
    int settleMs = 0;
    qint64 durationMs = 0;
};

struct Options
{
    PageKind kind = PageKind::View;
    QUrl pageUrl;
    int warmupCycles = 1;
    int measureCycles = 3;
    int settleMs = 200;
    ReleaseStrategy strategy = ReleaseStrategy::DeleteImmediate;
    bool control = false;
    bool trimBaseline = false;
    // 离屏渲染: 窗口不上屏, 用 grabWindow() 强制渲染一帧。
    // 测量时每轮会新建/销毁 25 个窗口, 显示在桌面上会一直闪, 所以默认开启离屏。
    bool headless = true;
    bool regions = false;
};

QString inapplicableReason(PageKind kind, ReleaseStrategy strategy);
RunReport run(const Options &opts);

} // namespace scenario
