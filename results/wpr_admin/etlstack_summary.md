# ETL 分配栈聚合

- ETL: D:\test\Shining_QT\results\wpr_admin\valloc.etl
- 命中分配: 18 次 / 5.10 GB
- 能解析出调用栈: 18 次 / 5.10 GB
- 符号目录: D:\test\Shining_QT\tools\symbols

## 按分配总量排序

| # | 分配点调用栈 (最内层 -> 最外层) | 分配总量 | 次数 | 单次最大 | 进程 |
|---:|---|---:|---:|---:|---|
| 1 | ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x934]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x1C65]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0xFA2]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x1EC]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x14FC]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x3E1]<br>... 省略 10 帧 ...<br>ntdll![?无本地PDB, 仅导出符号, 位移 +0x16C]<br>ntdll![?无本地PDB, 仅导出符号, 位移 +0x5A]<br>ntdll!LdrInitializeThunk | 4.00 GB | 1 | 4.00 GB | multipage_harness(51008) |
| 2 | ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x934]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x1C65]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0xFA2]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x1EC]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x14FC]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x1DF]<br>... 省略 27 帧 ...<br>multipage_harness!__scrt_common_main_seh  (F:\1\s\src\vctools\crt\vcstartup\src\startup\exe_common.inl:288)<br>kernel32!BaseThreadInitThunk<br>ntdll!RtlUserThreadStart | 1.00 GB | 16 | 64.07 MB | multipage_harness(51008) |
| 3 | ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x934]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x1C65]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0xFA2]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x1EC]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x14FC]<br>ntoskrnl![?无本地PDB, 仅导出符号, 位移 +0x1DF]<br>... 省略 32 帧 ...<br>d3d11![?无本地PDB, 仅导出符号, 位移 +0x9E]<br>d3d11![?无本地PDB, 仅导出符号, 位移 +0x4A3C]<br>... (栈深截断, 原始 77 帧) | 97.66 MB | 1 | 97.66 MB | multipage_harness(51008) |
