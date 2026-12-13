// TYChat-backend：服务端启动器。
//
// 设计约定（按需求）：
//   - 只提供 CLI，不接受命令行参数
//   - 所有启动配置都通过交互问答获取
//   - 收集完配置后拉起 node.exe + server\hub.js，并把子进程输出透传到当前控制台
//
// 为什么不用参数：目标用户是内网里的普通同事，双击就能起服务，
// 不需要记 --port / --invite 这些写法。

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <ctime>
#include <string>
#include <vector>

namespace {

std::wstring g_exeDir;

// ---------------------------------------------------------------------------
// 控制台
// ---------------------------------------------------------------------------

void setupConsole()
{
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    SetConsoleTitleW(L"TYChat 服务端");
}

void out(const std::string &s)
{
    std::fputs(s.c_str(), stdout);
    std::fflush(stdout);
}

void outLine(const std::string &s = std::string())
{
    out(s + "\n");
}

/** UTF-8 → UTF-16 */
std::wstring widen(const std::string &s)
{
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), &w[0], n);
    return w;
}

/** UTF-16 → UTF-8 */
std::string narrow(const std::wstring &w)
{
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

// ---------------------------------------------------------------------------
// 输入
// ---------------------------------------------------------------------------

std::string trim(const std::string &s)
{
    size_t b = 0;
    size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

/**
 * 读取一行。Windows 控制台在 UTF-8 代码页下，ReadConsoleW 最可靠
 * （std::cin 会受控制台代码页与输入法影响，中文容易乱）。
 */
std::string readLine()
{
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);

    // stdin 被重定向（脚本/管道）时走标准输入，便于自动化测试
    DWORD mode = 0;
    if (!GetConsoleMode(hIn, &mode)) {
        std::string s;
        if (!std::getline(std::cin, s)) return std::string();
        return trim(s);
    }

    std::wstring line;
    wchar_t buf[1024];

    while (true) {
        DWORD read = 0;
        if (!ReadConsoleW(hIn, buf, 1023, &read, nullptr)) {
            return std::string();
        }
        line.append(buf, read);
        if (!line.empty() && (line.back() == L'\n' || line.back() == L'\r')) break;
    }

    while (!line.empty() && (line.back() == L'\n' || line.back() == L'\r')) line.pop_back();
    return trim(narrow(line));
}

std::string ask(const std::string &prompt, const std::string &def, bool showDefault = true)
{
    if (showDefault && !def.empty()) {
        out(prompt + " [" + def + "]: ");
    } else {
        out(prompt + ": ");
    }
    std::string v = readLine();
    return v.empty() ? def : v;
}

bool askYes(const std::string &prompt, bool def)
{
    out(prompt + (def ? " (Y/n) [Y]: " : " (y/N) [N]: "));
    std::string v = readLine();
    if (v.empty()) return def;

    if (v == "y" || v == "Y" || v == "yes" || v == "YES" || v == "是") return true;
    if (v == "n" || v == "N" || v == "no" || v == "NO" || v == "否") return false;
    return def;
}

// ---------------------------------------------------------------------------
// 工具
// ---------------------------------------------------------------------------

std::string randomInvite()
{
    static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    std::srand(unsigned(std::time(nullptr)) ^ GetCurrentProcessId());
    std::string s;
    for (int i = 0; i < 6; ++i) s += alphabet[std::rand() % (sizeof(alphabet) - 1)];
    return s;
}

std::wstring appDataDir()
{
    wchar_t buf[MAX_PATH] = {0};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    if (n == 0) return L".";
    return std::wstring(buf);
}

bool fileExists(const std::wstring &p)
{
    DWORD attr = GetFileAttributesW(p.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

/** 命令行参数加引号 */
std::wstring quote(const std::wstring &s)
{
    return L"\"" + s + L"\"";
}

} // namespace

// ---------------------------------------------------------------------------

int main()
{
    setupConsole();

    wchar_t exePath[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring exeFull(exePath);
    size_t slash = exeFull.find_last_of(L"\\/");
    g_exeDir = (slash == std::wstring::npos) ? std::wstring(L".") : exeFull.substr(0, slash);

    const std::wstring nodeExe = g_exeDir + L"\\node\\node.exe";
    const std::wstring hubJs = g_exeDir + L"\\server\\hub.js";

    outLine();
    outLine("  ========================================================");
    outLine("                TYChat 服务端 (backend)");
    outLine("  ========================================================");
    outLine("  启动后同网段的同事可以用客户端连上来。");
    outLine("  下面几项直接回车就用方括号里的默认值。");
    outLine();

    if (!fileExists(nodeExe)) {
        outLine("  [错误] 找不到内置运行时：");
        outLine("         " + narrow(nodeExe));
        outLine("  请确认安装目录完整（node\\node.exe 存在）。");
        outLine();
        system("pause");
        return 1;
    }
    if (!fileExists(hubJs)) {
        outLine("  [错误] 找不到服务端脚本：");
        outLine("         " + narrow(hubJs));
        outLine("  请确认安装目录完整（server\\hub.js 存在）。");
        outLine();
        system("pause");
        return 1;
    }

    // ---- 交互收集配置 ----
    const std::string name = ask("  服务端名称", "TYChat Hub", true);
    std::string portText = ask("  监听端口", "8418", true);

    const std::string generatedInvite = randomInvite();
    const std::string invite = ask("  邀请码（给对方连接用）", generatedInvite, true);

    const bool isPublic = askYes("  允许同网段自动发现？选 n 则只能填 IP 连", true);

    const std::string defaultDb = narrow(appDataDir() + L"\\TYChat\\tychat.db");
    const std::string dbPath = ask("  数据库路径", defaultDb, true);

    // ---- 校验端口 ----
    int port = std::atoi(portText.c_str());
    if (port <= 0 || port > 65535) {
        outLine();
        outLine("  端口无效，改用默认 8418。");
        port = 8418;
    }

    // ---- 汇总确认 ----
    outLine();
    outLine("  --------------------------------------------------------");
    outLine("    服务端名称 : " + name);
    outLine("    监听端口   : " + std::to_string(port));
    outLine("    邀请码     : " + invite);
    outLine("    发现模式   : " + std::string(isPublic ? "公开（同网段可自动发现）" : "私有（只能 IP 直连）"));
    outLine("    数据库     : " + dbPath);
    outLine("  --------------------------------------------------------");
    outLine();

    if (!askYes("  确认启动？", true)) {
        outLine("  已取消。");
        return 0;
    }

    // ---- 准备命令行 ----
    std::wstring cmd;
    cmd += quote(nodeExe);
    cmd += L" --no-warnings ";
    cmd += quote(hubJs);
    cmd += L" --port " + std::to_wstring(port);
    cmd += L" --invite " + quote(widen(invite));
    cmd += L" --name " + quote(widen(name));
    cmd += L" --db " + quote(widen(dbPath));
    if (!isPublic) {
        cmd += L" --private true";
    }

    outLine();
    outLine("  正在启动 ...");
    outLine();

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE, 0, nullptr,
                             g_exeDir.c_str(), &si, &pi);
    if (!ok) {
        outLine("  [错误] 无法启动服务进程，错误码 " + std::to_string(GetLastError()));
        outLine();
        system("pause");
        return 1;
    }

    CloseHandle(pi.hThread);

    // 子进程与本进程共用控制台：Ctrl+C 会同时送达，服务端自己的 SIGINT 处理会优雅关闭
    WaitForSingleObject(pi.hProcess, INFINITE);

    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);

    outLine();
    outLine("  服务端已退出（退出码 " + std::to_string(int(code)) + "）。");

    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(hIn, &mode)) {
        outLine("  按回车关闭窗口。");
        std::getchar();
    }

    return int(code);
}
