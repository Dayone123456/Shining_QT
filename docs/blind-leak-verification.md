# 盲测验证: 工具链能不能在"不知道答案"的前提下定位未知泄漏

> 这份文档是第三轮(盲测)的完整记录。
> 目标不是"再证明一次工具能用", 而是回答一个更尖锐的问题:
> **如果泄漏的种类和量级是运行时随机决定的, 工具还能不能把它找出来?**

---

## 0. 为什么前两轮的结果不够

前两轮实测证明的是: 工具链在这个 harness 上能把泄漏指出来。
但那个 harness 的泄漏点是**写死的**四种(image / component / object / window),
而且写代码的人和做归因的人都是"我"。
在这种前提下, 工具只要认识那几行代码就会赢 —— 它证明的是"工具能复核已知答案",
不是"工具能定位未知问题"。

这两件事在真实工程里的差别很大:

- 复核已知答案: 你已经知道是谁分配的, 工具只是帮你把证据摆出来;
- 定位未知问题: 你只知道"内存涨了", 需要工具**先告诉你该看哪里**。

所以这轮加了盲测机制。

---

## 1. 盲测是怎么做到"盲"的

### 1.1 签名与量级由种子在进程内随机派生

harness 新增两个命令行选项:

```
multipage_harness --leak-random <seed> --ground-truth-out <path>
```

`--leak-random` 给定一个非负整数种子, 进程内用 splitmix64 把它派生成一组参数:

| 签名 | 随机维度 | 派生出的注入 |
|---|---|---|
| `image` | 宽 x 高, 各取自 {2048, 2560, 3072, 4096} | 每轮一张 ARGB32 位图 = 宽 x 高 x 4 字节 |
| `component` | 字面量元素个数 60000~150000 | 每次编译一份重 QML 组件并且永不释放 |
| `object` | 每轮实例数 2~12、每个实例的大数组长度 40000~60000 | 反复实例化对象, 每个对象持有自己的一份运行时构造的大数组 |
| `window` | 每轮窗口数 1~3、每个窗口的 Item 数 100~400 | 每次开一个独立编译内容、独立 show 出来的 QQuickView |

用 splitmix64 而不是裸 LCG, 是因为裸 LCG 的低位周期很短, 连续种子会落成
"种子 mod 4 = 签名" 这种可被质疑的规律。混合之后相邻种子的签名才是真正打散的,
同时仍然是**确定性的** —— 同一个 seed 永远得到同一个计划, 事后可以逐位复现。

### 1.2 真值写在工具链看不到的地方

派生出来的计划由 harness 写到 `--ground-truth-out` 指定的文件:

```
results/blind/seed007/
  truth/gt.json      <- 真值: 签名、参数、每轮数、可精确算出的注入字节数
  tool/harness.json  <- 工具侧唯一能看到的应用报告 (leakMode 字段被脱敏)
  tool/trace.json    <- memtrack 的分配记录
  tool/summary.json  <- analyze_alloc_trace.py 的归因结论
  score.json         <- 事后评分
```

工具链(memtrack + analyze_alloc_trace.py)**只读 `tool/` 目录**, 从不碰 `truth/`。

### 1.3 应用报告被脱敏

盲测模式下 harness 写出的报告里, `leakMode` 字段固定是 `<blinded>`,
不包含签名、也不包含种子。
编排器每轮都会自检这一点, 不合规直接记进报告的"盲测完整性自检"一节。

### 1.4 工具链的边界长什么样

```
   harness(注入未知泄漏)          工具链                        评分
   ------------------            ------------------------       -----------
   --leak-random 7  --->  memtrack 采集分配记录  --->  analyze_alloc_trace.py  --->  verify_blind_leak.py
        |                        (只看到 trace.json)         (只看到 trace.json)        (事后才读 gt.json)
        +--> truth/gt.json  ------------------- 工具链不可见 --------------------->  ^
```

---

## 2. 预注册的评分标准

标准写在 `scripts/verify_blind_leak.py` 顶部的 `RUBRIC` 表里, **跑分之前就写死**,
评分时不允许按结果调整。跑分命令:

```
python scripts/tools/10_blind_leak_test.py --seeds 32
```

### 2.1 四条判据

| 判据 | 内容 |
|---|---|
| **C1 命中** | 工具结论里存在一个存活分配站点, 其**调用点**(调用栈里第一个非系统帧)命中该签名预期的 (模块, 符号) |
| **C2 量级** | image 签名用确定性倍数区间 [0.6, 1.6] (理论值 = 轮数 x 宽 x 高 x 4); 其余签名用绝对下限 2 MB |
| **C3 判别** | 同一脚本的**无泄漏对照组**里, 同一 (模块, 符号) 的存活字节要小得多: 要求 leak >= 1.5 x control, 且绝对增量 >= 1 MB |
| **C4 排名** | 命中站点必须排在工具结论的前 5 名 (否则说明工具没把它当主要嫌疑) |

### 2.2 为什么必须要有对照组

这是整套标准里最关键的一条。

先看无泄漏对照组的实测结果(工具在没有注入任何泄漏的进程上照样会报"疑似泄漏"):

| 站点 | 存活 | 说明 |
|---|---:|---|
| Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId | 11.39 MB | 启动期固定开销 (噪声地板) |
| Qt6Gui!QEdidParser::parseEdidString | 2.93 MB |  |
| Qt6Quick!QSGBatchRenderer::Renderer::map | 0.28 MB |  |
| Qt6Qml!QQmlJavaScriptExpression::~QQmlJavaScriptExpression | 0.16 MB |  |
| Qt6Qml!QV4::Heap::InternalClass::changeVTableImpl | 0.11 MB |  |

也就是说: **工具在完全健康的进程上也会报出 11 MB 的"泄漏"**(Qt6Qml 的 V4 执行引擎启动缓冲)。
如果评分只看"有没有命中预期的模块+符号", 那么每一轮都会 PASS —— 这个测试就白做了。

> **注意(2026-12-07 更新)**: 这张表是**后加载模块补上之前**的测量。当时 memtrack
> 还看不见注入之后才加载进来的模块, 所以表里最大的只有 11.39 MB。补上之后,
> 同一个无泄漏对照组的存活总量变成 **150.87 MB**, top 站点变成 AMD 显卡驱动
> `amdxx64.dll` 的 **118.54 MB** —— 也就是说**这 11.39 MB 其实是个漏计**。
> 结论方向不变(工具在健康进程上照样会报出可观的量, 所以必须有对照组),
> 但真实的地板比这里写的高一个数量级。详见总报告 4.13.4 节。

所以 C3 要求: 同一模块+符号的存活量必须比无泄漏对照组高出 1.5 倍以上、
且绝对增量至少 1 MB。只有这样, "工具指到了正确的地方"才是有意义的结论。

### 2.3 判定只认"工具报出来的调用点", 不认整条栈

踩过的坑: 最初按整条调用栈匹配符号, 结果大位图泄漏那一轮被判成了 `window` 泄漏 ——
因为 `QImageData::create` 的栈里也带着 `Qt6Quick!QQuickWindow::grabWindow`(那是 harness 自己抓窗口留下的帧),
而 `window` 的符号表里有 `QSG`。

改成**只匹配调用点本身**(analyze_alloc_trace.py 报的那个 `模块!符号`)之后,
混淆矩阵才变成干净的对角线。

---

## 3. 实测结果

### 3.1 总览

- 轮次: 32 轮(种子 0 ~ 31), 每轮 8 个页面切换
- memtrack 记录阈值: 16384 字节
- 工具链: memtrack (进程内分配归因) + analyze_alloc_trace.py (按调用点聚合)
- **通过率: 32/32 = 100.0%**

### 3.2 混淆矩阵

行 = 真值签名, 列 = 工具结论指向的签名。
一格记作命中, 要求该签名在那一轮**四条判据全过**(而不只是"出现了这个模块")。

```
真值 \ 工具   image       component   object      window      
------------------------------------------------------------
image       10/10       0/10 (0/10) 0/10 (0/10) 0/10 (0/10) 
component   0/6 (0/6)   6/6         0/6 (0/6)   0/6 (0/6)   
object      0/10 (0/10) 0/10 (0/10) 10/10       0/10 (0/10) 
window      0/6 (0/6)   0/6 (0/6)   0/6 (0/6)   6/6         
```

### 3.3 逐轮结果

| seed | 真值签名 | 随机参数 | C1 | C2 | C3 | C4 | 结论 | 工具首要嫌疑 |
|---:|---|---|:-:|:-:|:-:|:-:|:--:|---|
| 0 | image | {"height": 2048, "width": 2560} | Y | Y | Y | Y | **PASS** | Qt6Gui!QImageData::create |
| 1 | object | {"arrayLength": 48280, "instancesPerRound": 11} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 2 | window | {"itemsPerView": 161, "viewsPerRound": 1} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 3 | object | {"arrayLength": 47293, "instancesPerRound": 10} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 4 | component | {"literalCount": 97816} | Y | Y | Y | Y | **PASS** | Qt6Qml!QmlIR::QmlUnitGenerator::generate |
| 5 | object | {"arrayLength": 54143, "instancesPerRound": 8} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 6 | image | {"height": 2560, "width": 2560} | Y | Y | Y | Y | **PASS** | Qt6Gui!QImageData::create |
| 7 | object | {"arrayLength": 52119, "instancesPerRound": 12} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 8 | image | {"height": 4096, "width": 3072} | Y | Y | Y | Y | **PASS** | Qt6Gui!QImageData::create |
| 9 | window | {"itemsPerView": 160, "viewsPerRound": 3} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 10 | window | {"itemsPerView": 361, "viewsPerRound": 1} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 11 | object | {"arrayLength": 56991, "instancesPerRound": 2} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 12 | object | {"arrayLength": 52568, "instancesPerRound": 11} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 13 | window | {"itemsPerView": 301, "viewsPerRound": 2} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 14 | object | {"arrayLength": 45646, "instancesPerRound": 6} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 15 | window | {"itemsPerView": 173, "viewsPerRound": 2} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 16 | object | {"arrayLength": 53778, "instancesPerRound": 6} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 17 | image | {"height": 4096, "width": 2560} | Y | Y | Y | Y | **PASS** | Qt6Gui!QImageData::create |
| 18 | image | {"height": 2560, "width": 3072} | Y | Y | Y | Y | **PASS** | Qt6Gui!QImageData::create |
| 19 | component | {"literalCount": 133256} | Y | Y | Y | Y | **PASS** | Qt6Qml!QmlIR::QmlUnitGenerator::generate |
| 20 | image | {"height": 4096, "width": 2048} | Y | Y | Y | Y | **PASS** | Qt6Gui!QImageData::create |
| 21 | object | {"arrayLength": 56306, "instancesPerRound": 3} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 22 | image | {"height": 3072, "width": 2560} | Y | Y | Y | Y | **PASS** | Qt6Gui!QImageData::create |
| 23 | image | {"height": 2048, "width": 2048} | Y | Y | Y | Y | **PASS** | Qt6Gui!QImageData::create |
| 24 | image | {"height": 2048, "width": 2560} | Y | Y | Y | Y | **PASS** | Qt6Gui!QImageData::create |
| 25 | object | {"arrayLength": 52445, "instancesPerRound": 6} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 26 | image | {"height": 2048, "width": 3072} | Y | Y | Y | Y | **PASS** | Qt6Gui!QImageData::create |
| 27 | component | {"literalCount": 103210} | Y | Y | Y | Y | **PASS** | Qt6Core!QArrayData::reallocateUnaligned |
| 28 | component | {"literalCount": 113010} | Y | Y | Y | Y | **PASS** | Qt6Core!QArrayData::reallocateUnaligned |
| 29 | component | {"literalCount": 78069} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |
| 30 | component | {"literalCount": 108041} | Y | Y | Y | Y | **PASS** | Qt6Qml!QmlIR::QmlUnitGenerator::generate |
| 31 | window | {"itemsPerView": 364, "viewsPerRound": 1} | Y | Y | Y | Y | **PASS** | Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId |

最后一列是**工具结论里排第一的站点**(按存活字节), 它不一定等于本轮判据命中的站点:
判据命中的是"符合该签名预期的 (模块, 符号) 且四条判据全过"的站点(在 top 5 内)。
例如 component 的几轮里, 排第一的是 harness 自己拼重 QML 源码时 QString 扩容的
`Qt6Core!QArrayData::reallocateUnaligned`, 而真正指向"QML 编译产物"的是
`Qt6Qml!QmlIR::QmlUnitGenerator::generate`。
---

## 4. 盲测过程中暴露出来的真实缺陷: memtrack 落盘重入死锁

盲测第一版在 16 KB 阈值下跑, 被测进程**全部以 `0xC0000409` 崩掉**(STATUS_STACK_BUFFER_OVERRUN)。
用 cdb 抓到栈之后, 根因非常清楚:

```
multipage_harness!memtrack::dump
  -> std::vector<uint64_t>::operator=            <- 持锁状态下拷贝 vector, 要分配内存
    -> operator new -> ucrtbase!malloc_base
      -> memtrack::hookRtlAllocateHeap
        -> memtrack::recordAllocation
          -> std::lock_guard<std::mutex>          <- 同一线程第二次 lock 同一个 std::mutex
            -> MSVCP140!std::_Throw_Cpp_error      <- resource deadlock
              -> terminate -> 0xC0000409
```

`dump()` 是 memtrack 的**周期落盘线程**调的(默认每 5 秒一次),
它在持有 `g_mutex` 的情况下拷贝 `std::vector`, 拷贝要分配内存,
分配又回到 hook 里, hook 里又要拿 `g_mutex` —— 同一把非递归互斥量锁两遍。
MSVC 的 `std::mutex::lock` 检测到这种自我死锁会抛 `std::system_error`,
在线程里没人接就 terminate。

**为什么之前没暴露**: 前两轮的用例都在 5 秒的自动落盘周期之前就跑完了,
落盘线程根本没来得及触发。盲测把进程跑长了, 这个 bug 才现形。

修法(`src/tools/memtrack/memtrack.cpp`):

1. 加一个 `std::atomic<bool> g_paused`, 落盘期间置位, 5 个 hook 的记录条件统一加上 `&& !g_paused.load()`;
   这样落盘线程自己的分配不会被记录, 也就不会在持锁状态下重入 hook;
2. `dump()` 里改成先 `reserve` 再 `assign`, 保证持锁期间不发生重新分配;
3. 用 RAII(`PauseGuard`)保证任何出口都会恢复标志。

> 这条是**工具的缺陷, 不是 harness 的问题**。
> 它的危险性在于: 内存调查工具把**被调查的程序**搞崩了。
> 如果是注入到用户真实工程里跑, 用户会以为"是它自己崩的"。

---

## 5. 这轮盲测**没有**证明什么(诚实边界)

| 项 | 状态 | 说明 |
|---|---|---|
| 盲测在**本工程 harness** 上有效 | **已实测** | 32 轮, 通过率 32/32 = 100.0%, 混淆矩阵对角线干净 |
| 盲测在**你的真实工程**上有效 | **未验证** | 本轮验证的是"工具链的自洽性", 真实工程的泄漏形态、符号可得性都不一样, 必须接进来重跑 |
| Qt 内部帧能落到**文件:行** | **做不到** | Qt 官方包无 PDB, 只能到函数名(导出表); 而且没有 PDB 时函数名**可能是错的**(DbgHelp 回退到"最近的导出符号") |
| 签名只有 4 种 | 是 | 这是人为选定的 4 类典型 Qt 泄漏形态, 不等于"覆盖了所有泄漏" |
| `component` / `object` 两个签名的**落点模块相同**(都是 Qt6Qml) | 是 | 二者靠**符号**区分(QmlIR 编译产物 vs V4 执行引擎缓冲); 这也说明模块级归因在 QML 类泄漏上不够, 必须看符号 |
| `window` 签名的落点符号**可信度低** | 是 | 它的实际落点是 Qt6Gui 里按窗口创建的 D3D11 设备/主题缓存, 但因为 Qt 无 PDB, 符号 `QEdidParser::parseEdidString` 是导出表回退的结果, **可能不准** |
| 盲测覆盖了**非 Qt** 的泄漏 | 未覆盖 | 本轮全部是 Qt/QML 泄漏 |
| 盲测覆盖了**后加载模块**的分配 | 盲测时未覆盖, 之后已补上 | 盲测跑的时候 memtrack 还不会改写后加载 DLL 的 IAT(2026-12-07 才补上)。补上之后重跑 32 轮: **32/32 仍全过, 混淆矩阵仍干净对角线**, 但噪声地板抬高、命中站点的排名余量变小, 详见总报告 4.13.4 节 |
| 盲测覆盖了 **GetProcAddress 直取导出地址**的分配 | 盲测时未覆盖, 之后已补上 | 这种调用没有 IAT 槽位, 靠 IAT 改写够不着(2026-12-08 才把 GetProcAddress 本身也纳入改写)。补上之后重跑 32 轮: **32/32 仍全过, 混淆矩阵仍干净对角线**, 详见总报告 4.14 节 |

---

## 6. 怎么复现

```
# 1. 编译
powershell -ExecutionPolicy Bypass -File scripts\build.ps1

# 2. 跑盲测 (32 轮 + 1 轮无泄漏对照组)
python scripts\tools\10_blind_leak_test.py --seeds 32

# 产出
results/blind/report.md      <- 逐轮结果 + 混淆矩阵
results/blind/report.json
results/blind/seedXXX/       <- 每轮的真值 / 工具输出 / 评分

# 3. 单独给某一轮打分 (想换阈值或换判据时)
python scripts\verify_blind_leak.py \
    --ground-truth results\blind\seed000\truth\gt.json \
    --summary      results\blind\seed000\tool\summary.json \
    --control-summary results\blind\control\tool\summary.json \
    --out          results\blind\seed000\score.json
```

改判据只需要改 `scripts/verify_blind_leak.py` 顶部的 `RUBRIC` 表,
然后 `python scripts\tools\10_blind_leak_test.py --seeds 32 --reuse` 重新评分(不用重跑采集)。

---

## 7. 复现性核对(全新克隆, 2026-12-07)

在**全新克隆**里把这套盲测又跑了一遍, 核对"远端提交 + 报告产物能不能完整复现"。

```
克隆: git clone --branch qt_memory_test --single-branch git@github.com:Dayone123456/Shining_QT.git
HEAD: 9e1edb5  (= origin/qt_memory_test = 本地工作区, 三者一致; 克隆后工作区干净)
编译: 从零 cmake + ninja + windeployqt, 18.7 秒, 7 个 exe + PDB 齐全
跑分: python scripts\tools\10_blind_leak_test.py --seeds 32   (32 轮 + 1 轮对照, 8.5 分钟)
```

### 7.1 完全可复现的部分

| 项 | 结果 |
|---|---|
| 通过率 | **32/32 = 100%**, 与原跑一致 |
| 每轮 verdict | **32/32 相同** |
| 四条判据(C1/C2/C3/C4)逐条 | **32/32 相同** |
| 命中的 (模块, 符号) | **32/32 相同** |
| 混淆矩阵**对角线** | **完全一致**(image 10/10、component 6/6、object 10/10、window 6/6) |
| 真值文件 `truth/gt.json` | **32/32 逐字节相同** —— 种子→计划的派生是完全确定的 |
| 对照组噪声地板 | `Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId` **11.39 MB, 两次完全一致** |

### 7.2 不能逐字节复现的部分(以及为什么)

文件级整体: 同名 **264** 个, 逐字节相同 **32** 个(全部是真值文件), 不同 **232** 个。

| 产物 | 数量 | 抖动 | 原因 |
|---|---|---|---|
| `seedNNN/truth/gt.json` | 32 | **逐字节相同** | 种子到泄漏计划的派生是纯函数(splitmix64), 完全确定 |
| `seedNNN/score.json` | 32 | 不同 | 里面嵌了命中站点的存活字节数, 随下面那条一起抖 |
| `seedNNN/summary.json` / `summary.md` | 32 + 32 | 不同 | 站点名与存活字节随下面那条一起抖 |
| `seedNNN/harness.json` / `harness.log` | 32 + 32 | 不同 | 内存快照本身就是运行期数据(commit / workingSet) |
| `seedNNN/trace.json` / `trace.json.txt` | 32 + 32 | 不同 | 分配地址每次不同; 记录条数会差几条(引擎启动期的一次性分配, 264 vs 269 条) |
| `report.json` / `report.md` | 1 + 1 | 不同 | 多一个生成时间戳 |

**命中站点的存活字节**是抖动最大的那一项: 中位偏差 **1.54%**, 90 分位 14.29%,
最大 **40.85%**(seed 15 window: 7.89 → 11.11 MB); 偏差 >15% 的有 3 轮。
`object` 签名尤其明显 —— V4 执行引擎内存池的实际大小与“引擎当时做了多少工作”有关
(92.05 → 70.58 MB)。

对照组噪声地板 `Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId` 两次都是 **11.39 MB**, 完全一致;
第二名 `QEdidParser::parseEdidString` 从 2.93 MB 变成 3.14 MB —— 同样是运行期抖动。

**结论层能对上, 是因为它不看具体字节数**, 只看“命中了哪个站点 / 过了哪几条判据”。

### 7.3 一处必须写下来的差异: 非对角线抖动了一格

原跑 `object` 行是 `[0, 0, 10, 0]`, 复现是 `[1, 0, 10, 0]` —— seed 16(object 轮)里,
Qt6Gui 的位图站点存活 **8.79 MB**(对照组同一站点 **0.00 MB**),
顺手也越过了 image 签名的量级下限(2 MB)与判别阈值, 于是"image"那一列也记了一次命中。

**结论本身没变**: 该轮的真实签名(object)仍然 10/10 全中, verdict 仍是 PASS。
这说明两件事:

1. **对角线是稳的, 非对角线对运行期噪声敏感** —— 评分的*结论*可复现, *计数*不可逐字节复现;
2. 判据留的余量是够的: 32 轮里只有 1 轮出现这种边界重叠, 且**不影响任何一轮的 PASS/FAIL**。

> 这也是为什么本节只把"结论层"(verdict / 判据 / 命中站点 / 对角线)当作可复现指标,
> 报告里的原始字节数只当"当次的观测值", 不当常量。

### 7.4 怎么自己再核对一次

比对脚本已经收进仓库, 不依赖本机这份克隆:

```powershell
python scripts\tools\11_compare_blind_runs.py ^
    --baseline results\blind ^
    --replica  D:\你的克隆\results\blind ^
    --seeds 32
```

它把"文件级"和"结论层"分开算, 并把非对角线抖动单独列成观察项。
退出码 0 = 结论层逐轮一致, 2 = 结论层有差异。

> 本节的复现核对是在**后加载模块补上之前**做的。补上之后噪声地板与排名余量
> 都变了(见总报告 4.13.4 节), 结论层仍然 32/32 一致。

---

## 8. 相关文档

- `docs/windows-memory-investigation-report.md` —— 总报告(第 4.10 节是本轮摘要)
- `docs/runbooks/09-memvad-memtrack-selfbuilt.md` —— 自研主线 runbook(第 5 节有落盘死锁这个坑)
- `scripts/verify_blind_leak.py` —— 预注册的评分标准
- `scripts/tools/10_blind_leak_test.py` —— 盲测编排器
- `scripts/tools/11_compare_blind_runs.py` —— 两次跑批的复现性比对(文件级 / 结论层 / 混淆矩阵)
