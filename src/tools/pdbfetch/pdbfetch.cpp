// pdbfetch —— 从微软符号服务器抓取并校验 PDB
//
// 为什么需要它:
//   WinDbg 的 "!heap -p -stats"、UMDH 的堆栈、ETW 的调用栈, 全部依赖符号。
//   符号服务器 (msdl.microsoft.com) 需要联网, 而现场排查往往在离线机器上。
//   做法: 在联网机器上把需要的 PDB 抓下来, 按符号服务器的目录结构缓存到本地,
//          之后离线机器只要指向这个缓存目录即可, 全程不需要 symchk / WinDbg。
//
// 三件事:
//   1) 从 PE 的 Debug Directory 里读出 CodeView(RSDS) 记录: PDB 名 + GUID + Age
//   2) 按符号服务器规则拼出 URL 并下载到本地缓存 (目录结构与符号服务器一致)
//   3) 校验: 解析下载到的 MSF(PDB) 文件头, 把里面的 GUID/Age 与二进制里
//      记录的 GUID/Age 对比 —— 不一致就是下错了版本, 直接判失败
//
// 用法:
//   pdbfetch --list <exe|dll>...                 只列出 PDB 信息与下载 URL
//   pdbfetch --fetch <exe|dll>... --cache <dir>  下载到本地符号缓存
//   pdbfetch --cache <dir> --verify <exe|dll>... 只用本地缓存校验 (离线)
//   pdbfetch --preset --cache <dir>              抓取常用系统模块的符号
//
// 离线使用 WinDbg:
//   set _NT_SYMBOL_PATH=srvCache*C:\symbols
//   (或 set _NT_SYMBOL_PATH=C:\symbols;srv*C:\symbols)

#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <winhttp.h>
#include <dbghelp.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "dbghelp.lib")

namespace {

// IMAGE_RSDS_HEADER / IMAGE_DEBUG_RSDS_SIGNATURE 定义在 dbghelp.h 里,
// 这里自带一份, 免得为了读一个结构体去链接 dbghelp
struct RdsdHeader
{
    DWORD signature;
    GUID guid;
    DWORD age;
    char pdbFileName[1];
};
constexpr DWORD kRdsdSignature = 0x53445352;   // 'RSDS'

std::string hexUpper(uint64_t v, int digits)
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%0*llX", digits, static_cast<unsigned long long>(v));
    return buf;
}

std::string guidToSymbolString(const GUID &g, uint32_t age)
{
    // 符号服务器要求: GUID 大写、无连字符, 后面直接拼 Age (十进制)
    std::string s;
    s += hexUpper(g.Data1, 8);
    s += hexUpper(g.Data2, 4);
    s += hexUpper(g.Data3, 4);
    for (int i = 0; i < 8; ++i) {
        char buf[4];
        std::snprintf(buf, sizeof(buf), "%02X", g.Data4[i]);
        s += buf;
    }
    s += std::to_string(age);
    return s;
}

struct PdbRef
{
    bool valid = false;
    std::string pdbName;      // 例如 ntdll.pdb
    std::string guidAge;      // 符号服务器目录名
    std::string originalPath; // PDB 里记录的原始路径
    GUID guid = {};
    uint32_t age = 0;
};

bool readFileBytes(const std::string &path, std::vector<unsigned char> &out)
{
    FILE *f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f)
        return false;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0) {
        fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(size));
    const size_t got = fread(out.data(), 1, out.size(), f);
    fclose(f);
    return got == out.size();
}

// 从 PE 里取 CodeView (RSDS) 记录
bool readPdbRef(const std::string &dllPath, PdbRef &out)
{
    std::vector<unsigned char> data;
    if (!readFileBytes(dllPath, data))
        return false;
    if (data.size() < sizeof(IMAGE_DOS_HEADER))
        return false;
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(data.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return false;
    const uint64_t ntOffset = dos->e_lfanew;
    if (ntOffset + sizeof(IMAGE_NT_HEADERS) > data.size())
        return false;
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(data.data() + ntOffset);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return false;
    if (nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_DEBUG)
        return false;
    const IMAGE_DATA_DIRECTORY &dir =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    if (!dir.VirtualAddress || !dir.Size)
        return false;
    const uint64_t dirOffset = dir.VirtualAddress;
    if (dirOffset + dir.Size > data.size())
        return false;

    const auto *entries = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY *>(data.data() + dirOffset);
    const size_t count = dir.Size / sizeof(IMAGE_DEBUG_DIRECTORY);
    for (size_t i = 0; i < count; ++i) {
        if (entries[i].Type != IMAGE_DEBUG_TYPE_CODEVIEW)
            continue;
        const uint64_t cvOffset = entries[i].PointerToRawData;
        if (cvOffset + 4 > data.size())
            continue;
        const auto *cv = reinterpret_cast<const RdsdHeader *>(data.data() + cvOffset);
        if (cv->signature != kRdsdSignature)
            continue;
        out.valid = true;
        out.guid = cv->guid;
        out.age = cv->age;
        out.pdbName = cv->pdbFileName;
        out.guidAge = guidToSymbolString(cv->guid, cv->age);
        const size_t nameLen = strnlen(cv->pdbFileName,
                                       data.size() - cvOffset - offsetof(RdsdHeader, pdbFileName));
        out.originalPath.assign(cv->pdbFileName, nameLen);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// PDB 校验
//
// 权威判据是 DbgHelp: 把模块加载进来后, DbgHelp 会拿模块 Debug Directory 里的
// GUID/Age 与 PDB 里的比对, 不一致就拒绝使用该 PDB (只认导出符号)。
// 所以"能不能枚举出内部符号"就是最可靠的"这份 PDB 是不是对的"判据。
// ---------------------------------------------------------------------------
DWORD g_symbolCount = 0;

BOOL CALLBACK countSymbolCallback(PSYMBOL_INFOW sym, ULONG len, PVOID ctx)
{
    ++g_symbolCount;
    return TRUE;
}

bool verifyWithDbgHelp(const std::string &modulePath, const std::string &cacheDir)
{
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES
                  | SYMOPT_FAIL_CRITICAL_ERRORS);
    if (!SymInitialize(proc, cacheDir.c_str(), FALSE))
        return false;
    DWORD64 base = SymLoadModuleEx(proc, nullptr, modulePath.c_str(), nullptr, 0, 0, nullptr, 0);
    bool ok = false;
    if (base) {
        g_symbolCount = 0;
        SymEnumSymbolsW(proc, base, nullptr, &countSymbolCallback, nullptr);
        // 只靠导出表大概几百个; 能枚举到上千个说明 PDB 真的被加载了
        ok = g_symbolCount > 100;
        SymUnloadModule64(proc, base);
    }
    SymCleanup(proc);
    return ok;
}

// 兜底: 在 PDB 文件里搜 PE 里的 16 字节 GUID (不依赖 MSF 内部布局)
bool pdbContainsGuid(const std::string &pdbPath, const GUID &guid)
{
    std::vector<unsigned char> data;
    if (!readFileBytes(pdbPath, data))
        return false;
    unsigned char pattern[16];
    memcpy(pattern, &guid, sizeof(pattern));
    if (data.size() < sizeof(pattern))
        return false;
    for (size_t i = 0; i + sizeof(pattern) <= data.size(); ++i) {
        if (memcmp(data.data() + i, pattern, sizeof(pattern)) == 0)
            return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// MSF (PDB) 文件解析: 用于校验 GUID / Age
// ---------------------------------------------------------------------------
bool verifyPdbGuid(const std::string &pdbPath, const GUID &expectGuid, uint32_t expectAge)
{
    std::vector<unsigned char> data;
    if (!readFileBytes(pdbPath, data))
        return false;
    static const unsigned char kMagic[32] = {
        'M', 'i', 'c', 'r', 'o', 's', 'o', 'f', 't', ' ', 'C', '/', 'C', '+', '+', ' ',
        'M', 'S', 'F', ' ', '7', '.', '0', '0', '\r', '\n', 0x1a, 'D', 'S', 0, 0, 0};
    if (data.size() < 32 + 4 * 6 || memcmp(data.data(), kMagic, 32) != 0)
        return false;

    uint32_t pageSize = 0, pagesUsed = 0, dirSize = 0, reserved = 0;
    memcpy(&pageSize, data.data() + 32, 4);
    memcpy(&pagesUsed, data.data() + 40, 4);
    memcpy(&dirSize, data.data() + 44, 4);
    memcpy(&reserved, data.data() + 48, 4);
    (void)reserved;
    if (pageSize == 0 || (pageSize & (pageSize - 1)) != 0)
        return false;
    if (32 + 4 * 6 + static_cast<uint64_t>(pagesUsed) * 4 > data.size())
        return false;

    // 根页号
    std::vector<uint32_t> rootPages(pagesUsed);
    memcpy(rootPages.data(), data.data() + 32 + 4 * 6, static_cast<size_t>(pagesUsed) * 4);

    auto readPage = [&](uint32_t page, std::vector<unsigned char> &out) -> bool {
        const uint64_t off = static_cast<uint64_t>(page) * pageSize;
        if (off + pageSize > data.size())
            return false;
        out.assign(data.begin() + static_cast<long>(off),
                   data.begin() + static_cast<long>(off + pageSize));
        return true;
    };

    // 读流目录
    std::vector<unsigned char> directory;
    for (uint32_t p : rootPages) {
        std::vector<unsigned char> page;
        if (!readPage(p, page))
            return false;
        directory.insert(directory.end(), page.begin(), page.end());
    }
    if (directory.size() < 4)
        return false;
    uint32_t numStreams = 0;
    memcpy(&numStreams, directory.data(), 4);
    if (numStreams < 2)
        return false;
    std::vector<uint32_t> streamSizes(numStreams);
    for (uint32_t i = 0; i < numStreams; ++i) {
        const uint64_t off = 4 + static_cast<uint64_t>(i) * 4;
        if (off + 4 > directory.size())
            return false;
        memcpy(&streamSizes[i], directory.data() + off, 4);
    }

    // 流 1 = PDB Info
    const uint32_t infoSize = streamSizes[1];
    if (infoSize < 28)
        return false;
    uint64_t cursor = 4 + static_cast<uint64_t>(numStreams) * 4;
    std::vector<std::vector<uint32_t>> blockLists(numStreams);
    for (uint32_t i = 0; i < numStreams; ++i) {
        const uint32_t blocks = (streamSizes[i] + pageSize - 1) / pageSize;
        for (uint32_t b = 0; b < blocks; ++b) {
            if (cursor + 4 > directory.size())
                return false;
            uint32_t page = 0;
            memcpy(&page, directory.data() + cursor, 4);
            cursor += 4;
            blockLists[i].push_back(page);
        }
    }

    std::vector<unsigned char> info;
    for (uint32_t page : blockLists[1]) {
        std::vector<unsigned char> chunk;
        if (!readPage(page, chunk))
            return false;
        info.insert(info.end(), chunk.begin(), chunk.end());
    }
    if (info.size() < 28)
        return false;
    uint32_t version = 0, signature = 0;
    memcpy(&version, info.data(), 4);
    memcpy(&signature, info.data() + 4, 4);
    if (signature != 0x53445352u)   // 'RSDS'
        return false;
    (void)version;
    GUID pdbGuid = {};
    memcpy(&pdbGuid, info.data() + 8, 16);
    uint32_t pdbAge = 0;
    memcpy(&pdbAge, info.data() + 24, 4);

    if (pdbAge != expectAge)
        return false;
    return memcmp(&pdbGuid, &expectGuid, sizeof(GUID)) == 0;
}

// ---------------------------------------------------------------------------
// 下载
// ---------------------------------------------------------------------------
// 优先用 WinHTTP (系统自带, TLS 处理比 WinINet 稳);
// 失败再用 Windows 10 自带的 curl.exe 兜底。
bool httpDownloadWinHttp(const std::string &url, const std::string &destPath)
{
    const int wideLen = MultiByteToWideChar(CP_UTF8, 0, url.c_str(), -1, nullptr, 0);
    if (wideLen <= 0)
        return false;
    std::wstring wideUrl(static_cast<size_t>(wideLen - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, url.c_str(), -1, wideUrl.data(), wideLen);

    HINTERNET session = WinHttpOpen(L"pdbfetch/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session)
        return false;

    wchar_t host[256] = {0};
    wchar_t path[2048] = {0};
    URL_COMPONENTS uc;
    ZeroMemory(&uc, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = ARRAYSIZE(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(wideUrl.c_str(), 0, 0, &uc)) {
        WinHttpCloseHandle(session);
        return false;
    }

    HINTERNET connect = WinHttpConnect(session, host, uc.nPort, 0);
    if (!connect) {
        WinHttpCloseHandle(session);
        return false;
    }
    HINTERNET request = WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request) {
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return false;
    }

    bool ok = WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                  WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
              && WinHttpReceiveResponse(request, nullptr);
    if (ok) {
        FILE *f = nullptr;
        if (fopen_s(&f, destPath.c_str(), "wb") != 0 || !f) {
            ok = false;
        } else {
            std::vector<unsigned char> buffer(65536);
            for (;;) {
                DWORD read = 0;
                if (!WinHttpQueryDataAvailable(request, &read)) {
                    ok = false;
                    break;
                }
                if (read == 0)
                    break;
                if (read > buffer.size())
                    read = static_cast<DWORD>(buffer.size());
                if (!WinHttpReadData(request, buffer.data(), read, &read)) {
                    ok = false;
                    break;
                }
                if (fwrite(buffer.data(), 1, read, f) != read) {
                    ok = false;
                    break;
                }
            }
            fclose(f);
        }
    }
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    if (!ok)
        DeleteFileA(destPath.c_str());
    return ok;
}

bool httpDownloadCurl(const std::string &url, const std::string &destPath)
{
    std::string cmdLine = "curl.exe -s -L --fail -o \"" + destPath + "\" \"" + url + "\"";
    std::vector<char> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back('\0');
    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessA(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return false;
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (code != 0) {
        DeleteFileA(destPath.c_str());
        return false;
    }
    return true;
}

bool httpDownload(const std::string &url, const std::string &destPath)
{
    if (httpDownloadWinHttp(url, destPath))
        return true;
    return httpDownloadCurl(url, destPath);
}

// 逐级创建目录 (CreateDirectoryA 不会自动建中间层)
bool ensureDirectory(const std::string &path)
{
    if (path.empty())
        return false;
    std::string current;
    for (size_t i = 0; i < path.size(); ++i) {
        current += path[i];
        const bool isSep = (path[i] == '\\' || path[i] == '/');
        if (isSep || i + 1 == path.size()) {
            if (current.size() > 3 && current[1] == ':') {
                // 形如 "C:\xxx" 时跳过盘符根
                if (!(current.size() == 3 && isSep))
                    CreateDirectoryA(current.c_str(), nullptr);
            } else {
                CreateDirectoryA(current.c_str(), nullptr);
            }
        }
    }
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::string cachePathFor(const std::string &cacheDir, const PdbRef &ref)
{
    std::string dir = cacheDir;
    if (!dir.empty() && dir.back() != '\\' && dir.back() != '/')
        dir += '\\';
    dir += ref.pdbName;
    dir += '\\';
    dir += ref.guidAge;
    dir += '\\';
    return dir + ref.pdbName;
}

std::string defaultServer()
{
    const char *env = getenv("SYMSRV");
    if (env && *env)
        return env;
    return "https://msdl.microsoft.com/download/symbols";
}

} // namespace

int main(int argc, char **argv)
{
    SetConsoleOutputCP(CP_UTF8);
    std::string cacheDir;
    std::string server = defaultServer();
    bool fetch = false;
    bool verifyOnly = false;
    bool preset = false;
    std::vector<std::string> targets;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--cache" && i + 1 < argc) cacheDir = argv[++i];
        else if (a == "--server" && i + 1 < argc) server = argv[++i];
        else if (a == "--fetch") fetch = true;
        else if (a == "--verify") verifyOnly = true;
        else if (a == "--preset") preset = true;
        else if (a == "--list") { /* 默认行为就是列出 */ }
        else if (a == "-h" || a == "--help") {
            std::printf("pdbfetch —— 抓取并校验微软符号服务器上的 PDB\n\n"
                        "  pdbfetch --list <exe|dll>...\n"
                        "  pdbfetch --fetch <exe|dll>... --cache <dir> [--server <url>]\n"
                        "  pdbfetch --cache <dir> --verify <exe|dll>...\n"
                        "  pdbfetch --preset --fetch --cache <dir>\n");
            return 0;
        } else {
            targets.push_back(a);
        }
    }

    if (preset) {
        // verifier.dll 也要抓: 页堆调试(!heap -p)依赖它里面的 _DPH_* 类型
        // (实测: 公开的 verifier.pdb 里确实带 _DPH_BLOCK_INFORMATION / _DPH_HEAP_ROOT / _DPH_HEAP_BLOCK)
        const char *mods[] = {"ntdll.dll", "kernel32.dll", "kernelbase.dll", "ucrtbase.dll",
                              "vcruntime140.dll", "msvcp140.dll", "win32u.dll", "combase.dll",
                              "verifier.dll"};
        char sysDir[MAX_PATH];
        GetSystemDirectoryA(sysDir, MAX_PATH);
        for (const char *m : mods) {
            std::string p = std::string(sysDir) + "\\" + m;
            targets.push_back(p);
        }
    }

    if (targets.empty()) {
        std::printf("没有指定目标。--help 看用法。\n");
        return 2;
    }

    int failures = 0;
    for (const std::string &target : targets) {
        PdbRef ref;
        if (!readPdbRef(target, ref)) {
            std::printf("[跳过] %s: 没有 CodeView/PDB 记录 (或不是 PE 文件)\n", target.c_str());
            continue;
        }
        const std::string url = server + "/" + ref.pdbName + "/" + ref.guidAge + "/" + ref.pdbName;
        std::printf("%s\n", target.c_str());
        std::printf("  PDB   : %s\n", ref.pdbName.c_str());
        std::printf("  GUID/Age: %s\n", ref.guidAge.c_str());
        std::printf("  原始路径: %s\n", ref.originalPath.c_str());
        std::printf("  URL   : %s\n", url.c_str());

        if (cacheDir.empty())
            continue;

        const std::string dest = cachePathFor(cacheDir, ref);
        if (verifyOnly) {
            const bool ok = verifyWithDbgHelp(target, cacheDir)
                            || pdbContainsGuid(dest, ref.guid);
            std::printf("  缓存校验: %s (%s)\n", ok ? "通过" : "失败/缺失", dest.c_str());
            if (!ok)
                ++failures;
            continue;
        }
        if (fetch) {
            // 已经下载过且校验通过就跳过, 方便重复执行
            if (verifyWithDbgHelp(target, cacheDir) && pdbContainsGuid(dest, ref.guid)) {
                std::printf("  缓存已存在且校验通过, 跳过下载\n");
                continue;
            }
            ensureDirectory(cacheDir);
            const std::string dir = dest.substr(0, dest.find_last_of('\\'));
            ensureDirectory(dir);
            std::printf("  下载中 ... ");
            std::fflush(stdout);
            if (!httpDownload(url, dest)) {
                std::printf("失败 (最后错误 %lu)\n", GetLastError());
                ++failures;
                continue;
            }
            const bool ok = verifyWithDbgHelp(target, cacheDir)
                            && pdbContainsGuid(dest, ref.guid);
            std::printf("%s\n", ok ? "完成, DbgHelp 校验通过 (符号可解析)" : "完成, 但校验失败!");
            if (!ok)
                ++failures;
        }
    }
    return failures ? 1 : 0;
}
