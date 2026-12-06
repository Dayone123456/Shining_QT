==== memtrack 分配归因汇总 ====
记录条数: 32   总分配: 1.25 GB   仍存活: 1.00 GB   丢弃: 0
记录阈值: >= 16.00 MB
覆盖率: 跟踪到的分配量 = 进程提交量的 324.4%

---- 按调用点汇总 (按分配总量) ----
调用点                                                    分配总量          仍存活       次数         单次最大
Qt6Gui!QImageData::create                           1.00 GB      1.00 GB       16     64.00 MB
Qt6Core!QArrayData::allocate1                     256.00 MB       0.00 B       16     16.00 MB

---- 疑似泄漏 (分配后从未释放) ----
Qt6Gui!QImageData::create                      存活      1.00 GB  次数 16
        multipage_harness!memtrack::`anonymous namespace'::captureFrames
        multipage_harness!memtrack::`anonymous namespace'::recordAllocation
        multipage_harness!memtrack::`anonymous namespace'::hookRtlAllocateHeap
        ucrtbase!malloc_base
        Qt6Gui!QImageData::create
        Qt6Gui!QImage::QImage
