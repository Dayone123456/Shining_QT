#pragma once

#include <QString>
#include <QStringList>

namespace uitest {

/// 命令行参数
struct Options
{
    QStringList scenarios;        ///< 要跑的场景, 空表示全部
    int         iterations = 20;   ///< 循环类场景的迭代次数
    QString    pluginDir;          ///< 插件目录, 默认 <exe 目录>/plugins
    QString    reportDir;          ///< 报告输出目录, 空表示不写文件
    QString    platform = QStringLiteral("offscreen"); ///< Qt 平台插件
    bool       gui = false;        ///< 是否真的显示窗口并进入事件循环
    bool       verbose = false;
    bool       listOnly = false;
};

/// 解析命令行
bool parseOptions(const QStringList& args, Options& out, QString& error);

} // namespace uitest
