==== memtrack 分配归因汇总 ====
记录条数: 496   总分配: 409.68 MB   仍存活: 48.96 MB   丢弃: 0
记录阈值: >= 16.00 KB

---- 按调用点汇总 (按分配总量) ----
调用点                                                    分配总量          仍存活       次数         单次最大
Qt6Core!QArrayData::reallocateUnaligned           148.40 MB     17.19 MB      177      8.00 MB
Qt6Core!QArrayData::allocate1                     144.92 MB      2.26 MB      119     16.00 MB
Qt6Gui!QImageData::create                          61.52 MB       0.00 B        7      8.79 MB
Qt6Qml!QmlIR::QmlUnitGenerator::generate           12.83 MB     12.83 MB        7      1.83 MB
Qt6Qml!QV4::Compiler::JSUnitGenerator::generat     12.82 MB       0.00 B        7      1.83 MB
Qt6Core!QArrayData::allocate2                      11.96 MB      1.49 MB        8      1.49 MB
Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId        11.33 MB     11.33 MB       20      4.26 MB
Qt6Gui!QEdidParser::parseEdidString                 3.11 MB      2.97 MB      101    157.50 KB
d3d9!                                             741.12 KB       0.00 B        4    310.41 KB
Qt6Gui!QWindowsDirectWriteFontDatabase::popula    612.14 KB       0.00 B        1    612.14 KB
Qt6Qml!QV4::Compiler::StringTableGenerator::al    384.00 KB     32.00 KB       16     32.00 KB
Qt6Quick!QSGBatchRenderer::Renderer::map          288.00 KB    288.00 KB        2    256.00 KB
Qt6Qml!QQmlJavaScriptExpression::~QQmlJavaScri    168.05 KB    168.05 KB        3     56.02 KB
Qt6Qml!QV4::Heap::InternalClass::changeVTableI    112.23 KB    112.23 KB        3     64.05 KB
urlmon!GetZoneFromAlternateDataStreamEx           112.00 KB       0.00 B        7     16.00 KB
Qt6Qml!QV4::IdentifierTable::addEntry              96.12 KB     32.02 KB        4     32.02 KB
Qt6Qml!QQmlJavaScriptExpression::allocatePrope     72.02 KB     72.02 KB        1     72.02 KB
d3d11!                                             69.62 KB     69.62 KB        2     46.98 KB
DWrite!DWriteCreateFactory                         64.02 KB     64.02 KB        1     64.02 KB
Qt6Core!QMetaObjectBuilder::toMetaObject           39.86 KB     39.86 KB        1     39.86 KB
win32u!NtUserCreateWindowEx                        32.10 KB       0.00 B        2     16.05 KB
Qt6Qml!QV4::IdentifierTable::sweep                 32.02 KB     32.02 KB        1     32.02 KB
d3d9!Direct3DCreate9Ex                             21.45 KB       0.00 B        1     21.45 KB
Qt6Core!QArrayData::allocate                       16.00 KB     16.00 KB        1     16.00 KB

---- 疑似泄漏 (分配后从未释放) ----
Qt6Core!QArrayData::reallocateUnaligned        存活     17.19 MB  次数 177
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlReAllocateHeap
        ucrtbase!realloc_base
        Qt6Core!QArrayData::reallocateUnaligned
        Qt6Qml!QQmlMetaType::valueType
Qt6Core!QArrayData::allocate1                  存活      2.26 MB  次数 119
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        ucrtbase!malloc_base
        Qt6Core!QArrayData::allocate1
        Qt6Core!QByteArray::QByteArray
Qt6Qml!QmlIR::QmlUnitGenerator::generate       存活     12.83 MB  次数 7
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlReAllocateHeap
        ucrtbase!realloc_base
        Qt6Qml!QmlIR::QmlUnitGenerator::generate
        Qt6Qml!QQmlType::version
Qt6Core!QArrayData::allocate2                  存活      1.49 MB  次数 8
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        ucrtbase!malloc_base
        Qt6Core!QArrayData::allocate2
        Qt6Core!QString::QString
Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId    存活     11.33 MB  次数 20
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookVirtualAlloc
        Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId
        Qt6Qml!QQmlEnginePrivate::_qt_property_translationLanguage_offset
        Qt6Qml!QV4::ExecutionEngine::ExecutionEngine
Qt6Gui!QEdidParser::parseEdidString            存活      2.97 MB  次数 101
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        ucrtbase!malloc_base
        Qt6Gui!QEdidParser::parseEdidString
        Qt6Gui!QWindowsThemeCache::themeName
Qt6Qml!QV4::Compiler::StringTableGenerator::al 存活     32.00 KB  次数 16
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlReAllocateHeap
        ucrtbase!realloc_base
        Qt6Qml!QV4::Compiler::StringTableGenerator::allStrings
        Qt6Qml!QQmlJS::Parser::parse
Qt6Quick!QSGBatchRenderer::Renderer::map       存活    288.00 KB  次数 2
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlReAllocateHeap
        ucrtbase!realloc_base
        Qt6Quick!QSGBatchRenderer::Renderer::map
        Qt6Quick!QSGBatchRenderer::Renderer::uploadBatch
Qt6Qml!QQmlJavaScriptExpression::~QQmlJavaScri 存活    168.05 KB  次数 3
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        ucrtbase!malloc_base
        Qt6Qml!QQmlJavaScriptExpression::~QQmlJavaScriptExpression
        Qt6Qml!QQmlPropertyCapture::captureNonBindableProperty
Qt6Qml!QV4::Heap::InternalClass::changeVTableI 存活    112.23 KB  次数 3
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        ucrtbase!malloc_base
        Qt6Qml!QV4::Heap::InternalClass::changeVTableImpl
        Qt6Qml!QV4::IdentifierTable::sweep
Qt6Qml!QV4::IdentifierTable::addEntry          存活     32.02 KB  次数 4
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        ucrtbase!malloc_base
        Qt6Qml!QV4::IdentifierTable::addEntry
        Qt6Qml!QV4::IdentifierTable::asPropertyKeyImpl
Qt6Qml!QQmlJavaScriptExpression::allocatePrope 存活     72.02 KB  次数 1
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        ucrtbase!malloc_base
        Qt6Qml!QQmlJavaScriptExpression::allocatePropertyChangeTrigger
        Qt6Qml!QQmlPropertyCapture::captureBindableProperty
d3d11!                                         存活     69.62 KB  次数 2
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        d3d11!
        d3d11!D3D11CoreCreateLayeredDevice
        d3d11!D3DPerformance_SetMarker
DWrite!DWriteCreateFactory                     存活     64.02 KB  次数 1
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        ucrtbase!malloc_base
        ucrtbase!o___stdio_common_vswprintf
        DWrite!DWriteCreateFactory
Qt6Core!QMetaObjectBuilder::toMetaObject       存活     39.86 KB  次数 1
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        ucrtbase!malloc_base
        Qt6Core!QMetaObjectBuilder::toMetaObject
        Qt6Qml!QQmlType::index
Qt6Qml!QV4::IdentifierTable::sweep             存活     32.02 KB  次数 1
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        ucrtbase!malloc_base
        Qt6Qml!QV4::IdentifierTable::sweep
        Qt6Qml!QV4::MemoryManager::collectFromJSStack
Qt6Core!QArrayData::allocate                   存活     16.00 KB  次数 1
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        ucrtbase!malloc_base
        Qt6Core!QArrayData::allocate
        Qt6Core!QArrayData::allocate
