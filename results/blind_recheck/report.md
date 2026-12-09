# 盲测报告: 工具链能否在不知道答案的前提下定位未知泄漏

- 生成时间: 2026-12-09 15:16:58
- 轮次: 32 (种子 0..31), 页面脚本: `home,list,gallery,heavy,home,list,gallery,heavy`
- memtrack 记录阈值: 16384 字节
- 工具链: memtrack (进程内分配归因) + analyze_alloc_trace.py (站点聚合)
- 评分标准: scripts/verify_blind_leak.py 里预注册的 RUBRIC 表 (跑分前写死)

## 1. 判定标准 (预注册)

| 判据 | 含义 |
|---|---|
| C1 命中 | 工具结论里存在存活站点, 其调用栈命中该签名预期的 (模块, 符号) |
| C2 量级 | image 用确定性倍数区间 [0.6, 1.6]; 其余用绝对下限 2 MB |
| C3 判别 | 同模块+符号的存活量 >= 对照组 1.5 倍, 且绝对增量 >= 1 MB |
| C4 排名 | 命中站点排在工具结论前 5 名 |

## 2. 对照组 (无泄漏)

无任何注入、脚本与盲测轮完全相同。工具仍然会报出这些站点 —— 它们是
进程启动期的固定开销, 是这套工具的**噪声地板**, 也是 C3 判别的基准。

| 站点 | 存活 |
|---|---:|
| `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` | 118.54 MB |
| `Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId` | 11.39 MB |
| `amdxx64!boost::serialization::singleton<std::set<boost::serialization::void_cast_detail::void_caster const * __ptr64,boost::serialization::void_cast_detail::void_caster_compare,std::allocator<boost::serialization::void_cast_detail::void_caster const * __ptr64> > >::is_destroyed` | 9.78 MB |
| `Qt6Gui!QEdidParser::parseEdidString` | 2.93 MB |
| `amdxx64!` | 0.33 MB |

## 3. 逐轮结果

| seed | 真值签名 | 参数 | C1 | C2 | C3 | C4 | 结论 | 工具首要嫌疑 |
|---:|---|---|:-:|:-:|:-:|:-:|:--:|---|
| 0 | image | `{"height": 2048, "width": 2560}` | Y | Y | Y | Y | **PASS** | `Qt6Gui!QImageData::create` |
| 1 | object | `{"arrayLength": 48280, "instancesPerRound": 11}` | Y | Y | Y | Y | **PASS** | `Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId` |
| 2 | window | `{"itemsPerView": 161, "viewsPerRound": 1}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 3 | object | `{"arrayLength": 47293, "instancesPerRound": 10}` | Y | Y | Y | Y | **PASS** | `Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId` |
| 4 | component | `{"literalCount": 97816}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 5 | object | `{"arrayLength": 54143, "instancesPerRound": 8}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 6 | image | `{"height": 2560, "width": 2560}` | Y | Y | Y | Y | **PASS** | `Qt6Gui!QImageData::create` |
| 7 | object | `{"arrayLength": 52119, "instancesPerRound": 12}` | Y | Y | Y | Y | **PASS** | `Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId` |
| 8 | image | `{"height": 4096, "width": 3072}` | Y | Y | Y | Y | **PASS** | `Qt6Gui!QImageData::create` |
| 9 | window | `{"itemsPerView": 160, "viewsPerRound": 3}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 10 | window | `{"itemsPerView": 361, "viewsPerRound": 1}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 11 | object | `{"arrayLength": 56991, "instancesPerRound": 2}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 12 | object | `{"arrayLength": 52568, "instancesPerRound": 11}` | Y | Y | Y | Y | **PASS** | `Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId` |
| 13 | window | `{"itemsPerView": 301, "viewsPerRound": 2}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 14 | object | `{"arrayLength": 45646, "instancesPerRound": 6}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 15 | window | `{"itemsPerView": 173, "viewsPerRound": 2}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 16 | object | `{"arrayLength": 53778, "instancesPerRound": 6}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 17 | image | `{"height": 4096, "width": 2560}` | Y | Y | Y | Y | **PASS** | `Qt6Gui!QImageData::create` |
| 18 | image | `{"height": 2560, "width": 3072}` | Y | Y | Y | Y | **PASS** | `Qt6Gui!QImageData::create` |
| 19 | component | `{"literalCount": 133256}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 20 | image | `{"height": 4096, "width": 2048}` | Y | Y | Y | Y | **PASS** | `Qt6Gui!QImageData::create` |
| 21 | object | `{"arrayLength": 56306, "instancesPerRound": 3}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 22 | image | `{"height": 3072, "width": 2560}` | Y | Y | Y | Y | **PASS** | `Qt6Gui!QImageData::create` |
| 23 | image | `{"height": 2048, "width": 2048}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 24 | image | `{"height": 2048, "width": 2560}` | Y | Y | Y | Y | **PASS** | `Qt6Gui!QImageData::create` |
| 25 | object | `{"arrayLength": 52445, "instancesPerRound": 6}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 26 | image | `{"height": 2048, "width": 3072}` | Y | Y | Y | Y | **PASS** | `Qt6Gui!QImageData::create` |
| 27 | component | `{"literalCount": 103210}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 28 | component | `{"literalCount": 113010}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 29 | component | `{"literalCount": 78069}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 30 | component | `{"literalCount": 108041}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |
| 31 | window | `{"itemsPerView": 364, "viewsPerRound": 1}` | Y | Y | Y | Y | **PASS** | `amdxx64!boost::archive::detail::iserializer<sc_xml_iarchive,_SC_SI_PS_ATTR_CH_ENTRY>::load_object_data` |


**通过率: 32 / 32 = 100.0%**

## 4. 混淆矩阵

行 = 真值签名, 列 = 工具结论命中的签名 (命中且量级达标才计数)。
对角线高 = 工具在不知道答案的情况下, 每次都指对了地方。

| 真值 \ 工具 | image | component | object | window |
|---|---:|---:|---:|---:|
| **image** | 10/10 | 0/10 | 0/10 | 0/10 |
| **component** | 0/6 | 6/6 | 0/6 | 0/6 |
| **object** | 0/10 | 0/10 | 10/10 | 0/10 |
| **window** | 0/6 | 0/6 | 0/6 | 6/6 |

## 5. 盲测完整性自检

- 全部 32 轮的工具侧报告 leakMode 均为 <blinded>, 未泄露签名。
- 真值文件写在 seed*/truth/gt.json, 工具链只读 seed*/tool/*。

