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
#include <shlobj.h>

#include <cctype>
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

/**
 * Roaming AppData 目录。
 *
 * 优先用 Known Folder 接口：环境变量在某些启动方式下会被改写（例如经由
 * MSYS/POSIX 层启动时会变成 /c/Users/... 形式），用它更可靠。
 */
std::wstring appDataDir()
{
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p)) && p != nullptr) {
        std::wstring s(p);
        CoTaskMemFree(p);
        return s;
    }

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

/** 路径是否全部为 ASCII 字符 */
// （已不再使用：数据库改为放在程序目录的 settings 下）

// 定义在后面的「文件读写」段
bool ensureDir(const std::wstring &dir);

/** 目录是否可写：写一个探针文件再删掉 */
bool isDirWritable(const std::wstring &dir)
{
    const std::wstring probe = dir + L"\\.tychat-probe";
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    DeleteFileW(probe.c_str());
    return true;
}

/** 命令行参数加引号 */
std::wstring quote(const std::wstring &s)
{
    return L"\"" + s + L"\"";
}

// ---------------------------------------------------------------------------
// 文件读写（宽路径走 Win32，避免 std::ifstream 的窄路径限制）
// ---------------------------------------------------------------------------

DWORD g_lastFileError = 0;

bool ensureDir(const std::wstring &dir)
{
    g_lastFileError = 0;
    DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) {
        if (attr & FILE_ATTRIBUTE_DIRECTORY) return true;
        g_lastFileError = ERROR_ALREADY_EXISTS; // 同名文件占位
        return false;
    }
    if (CreateDirectoryW(dir.c_str(), nullptr) != 0) return true;
    g_lastFileError = GetLastError();
    return false;
}

bool writeFileUtf8(const std::wstring &path, const std::string &data)
{
    g_lastFileError = 0;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        g_lastFileError = GetLastError();
        return false;
    }

    DWORD written = 0;
    const BOOL ok = WriteFile(h, data.data(), DWORD(data.size()), &written, nullptr);
    if (!ok || written != data.size()) g_lastFileError = GetLastError();
    CloseHandle(h);
    return ok != FALSE && written == data.size();
}

std::string readFileUtf8(const std::wstring &path)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::string();

    std::string out;
    char buf[4096];
    DWORD read = 0;
    while (ReadFile(h, buf, sizeof(buf), &read, nullptr) && read > 0) {
        out.append(buf, read);
    }
    CloseHandle(h);
    return out;
}

/** JSON 字符串转义（UTF-8 原样保留，只处理引号/反斜杠/控制字符） */
std::string jsonEscape(const std::string &s)
{
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char b[8];
                std::snprintf(b, sizeof(b), "\\u%04x", c);
                out += b;
            } else {
                out += char(c);
            }
        }
    }
    return out;
}

std::string nowText()
{
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &t);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
    return buf;
}

// ---------------------------------------------------------------------------
// 配置持久化：%APPDATA%\TYChat\hub.config
// ---------------------------------------------------------------------------

struct HubConfig
{
    std::string name;
    std::string port;
    std::string invite;
    std::string db;
    bool isPublic = true;
    bool loaded = false;
};

HubConfig loadConfig(const std::wstring &path)
{
    HubConfig c;
    const std::string text = readFileUtf8(path);
    if (text.empty()) return c;

    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();

        std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;

        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;

        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);

        if (key == "name") c.name = value;
        else if (key == "port") c.port = value;
        else if (key == "invite") c.invite = value;
        else if (key == "db") c.db = value;
        else if (key == "public") c.isPublic = (value != "0");
    }

    c.loaded = !(c.name.empty() && c.port.empty() && c.invite.empty());
    return c;
}

bool saveConfig(const std::wstring &path, const HubConfig &c)
{
    std::string text;
    text += "# TYChat 服务端配置（由 TYChat-backend 自动生成，可直接编辑）\n";
    text += "name=" + c.name + "\n";
    text += "port=" + c.port + "\n";
    text += "invite=" + c.invite + "\n";
    text += "public=" + std::string(c.isPublic ? "1" : "0") + "\n";
    text += "db=" + c.db + "\n";
    return writeFileUtf8(path, text);
}

/** 写入运行状态，主程序「运行状态」动作会读取它 */
bool writeState(const std::wstring &path, DWORD pid, const HubConfig &c, int port)
{
    std::string json = "{\n";
    json += "  \"pid\": " + std::to_string(unsigned(pid)) + ",\n";
    json += "  \"name\": \"" + jsonEscape(c.name) + "\",\n";
    json += "  \"port\": " + std::to_string(port) + ",\n";
    json += "  \"invite\": \"" + jsonEscape(c.invite) + "\",\n";
    json += "  \"discovery\": \"" + std::string(c.isPublic ? "公开" : "私有") + "\",\n";
    json += "  \"db\": \"" + jsonEscape(c.db) + "\",\n";
    json += "  \"started\": \"" + nowText() + "\"\n";
    json += "}\n";
    return writeFileUtf8(path, json);
}

// ---------------------------------------------------------------------------
// XPR 插件 RPC 模式
//
// 客户端内核以 stdio NDJSON JSON-RPC 驱动本程序（XPR_STDIO=rpc）：
//   - stdout 只能写协议帧（JSON 行）；人类日志走 stderr（内核收进插件面板）
//   - 启动后立刻发 PluginHello 握手，并拉起 node + server/hub.js
//     （子进程输出改写进 settings/hub.log，避免污染协议流）
//   - 响应 HostPing / HostPipelineInvoke（一律 pass）/ HostShutdown
//   - 订阅 AppReady（清单 subscriptions）：收到后 HostNotify 通知端口/邀请码；HostLog 上报关键状态
//     （清单 permissions 声明 Notify；未授予时内核拒绝，日志已有记录）
//   - 首次配置请在「服务端」菜单以控制台模式先运行一次
// ---------------------------------------------------------------------------

void rpcOut(const std::string &line)
{
    std::fputs(line.c_str(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

void rpcLog(const std::string &message)
{
    std::fputs(("[xpr-hub] " + message + "\n").c_str(), stderr);
    std::fflush(stderr);
}

std::string rpcStringField(const std::string &line, const char *key)
{
    const std::string pat = std::string("\"") + key + "\"";
    size_t p = line.find(pat);
    if (p == std::string::npos) return std::string();
    p = line.find(':', p + pat.size());
    if (p == std::string::npos) return std::string();
    ++p;
    while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
    if (p >= line.size() || line[p] != '"') return std::string();
    ++p;
    std::string out;
    while (p < line.size() && line[p] != '"') {
        if (line[p] == '\\' && p + 1 < line.size()) {
            ++p;
            out.push_back(line[p]);
        } else {
            out.push_back(line[p]);
        }
        ++p;
    }
    return out;
}

std::string rpcIdToken(const std::string &line)
{
    const std::string pat = "\"id\"";
    size_t p = line.find(pat);
    if (p == std::string::npos) return std::string(); // 通知没有 id
    p = line.find(':', p + pat.size());
    if (p == std::string::npos) return std::string();
    ++p;
    while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
    if (p >= line.size()) return std::string();
    if (line[p] == '"') {
        size_t e = p + 1;
        while (e < line.size() && line[e] != '"') {
            if (line[e] == '\\') ++e;
            ++e;
        }
        if (e >= line.size()) return std::string();
        return line.substr(p, e - p + 1);
    }
    size_t e = p;
    while (e < line.size()
           && (std::isdigit(static_cast<unsigned char>(line[e])) || line[e] == '-')) {
        ++e;
    }
    return line.substr(p, e - p);
}

/** 发一个 插件→内核 的 RPC 请求（不等回包；内核按 id 回 result/error，本程序忽略） */
void rpcSendRequest(const char *id, const char *method, const std::string &paramsJson)
{
    rpcOut(std::string("{\"jsonrpc\":\"2.0\",\"id\":\"") + id + "\",\"method\":\"" + method +
           "\",\"params\":" + paramsJson + "}");
}

/** HostNotify（需清单声明并授予 Notify；未授予时内核回 -32003，忽略） */
void rpcNotify(const std::string &title, const std::string &body)
{
    rpcSendRequest("notify", "HostNotify",
                   "{\"title\":\"" + jsonEscape(title) + "\",\"body\":\"" + jsonEscape(body) + "\"}");
}

/** HostLog（无需权限）：关键状态写进插件日志（插件面板可见） */
void rpcHostLog(const std::string &level, const std::string &message)
{
    rpcSendRequest("log", "HostLog",
                   "{\"level\":\"" + jsonEscape(level) + "\",\"message\":\"" + jsonEscape(message) + "\"}");
}

int runRpcMode(const std::wstring &nodeExe, const std::wstring &hubJs)
{
    rpcLog("RPC 模式启动（无控制台）");

    const std::wstring cfgDir = g_exeDir + L"\\settings";
    ensureDir(cfgDir);
    const std::wstring cfgPath = cfgDir + L"\\hub.config";
    const std::wstring statePath = cfgDir + L"\\hub.state";
    const std::wstring logPath = cfgDir + L"\\hub.log";

    HubConfig cfg = loadConfig(cfgPath);
    if (!cfg.loaded || cfg.port.empty()) {
        cfg.name = "TYChat Hub";
        cfg.port = "8418";
        cfg.invite = randomInvite();
        cfg.db = narrow(cfgDir + L"\\tychat.db");
        cfg.isPublic = true;
        cfg.loaded = true;
        rpcLog("没有已保存的配置：使用默认端口 8418 与随机邀请码（可在控制台模式重新配置）");
    }

    const int port = std::atoi(cfg.port.c_str());

    if (!fileExists(nodeExe)) {
        rpcLog("找不到 node\\node.exe");
        return 1;
    }
    if (!fileExists(hubJs)) {
        rpcLog("找不到 server\\hub.js");
        return 1;
    }

    // 子进程的 stdio 改到 NUL / 日志文件：stdout 必须留给协议帧
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE hNull = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE hLog = CreateFileW(logPath.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hLog == INVALID_HANDLE_VALUE) hLog = hNull;

    std::wstring cmd;
    cmd += quote(nodeExe);
    cmd += L" --no-warnings ";
    cmd += quote(hubJs);
    cmd += L" --port " + std::to_wstring(port);
    cmd += L" --invite " + quote(widen(cfg.invite));
    cmd += L" --name " + quote(widen(cfg.name));
    cmd += L" --db " + quote(widen(cfg.db));
    if (!cfg.isPublic) cmd += L" --private true";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = hNull;
    si.hStdOutput = hLog;
    si.hStdError = hLog;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    const BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE, 0, nullptr,
                                   g_exeDir.c_str(), &si, &pi);
    if (hLog != hNull && hLog != INVALID_HANDLE_VALUE) CloseHandle(hLog);
    if (hNull != INVALID_HANDLE_VALUE) CloseHandle(hNull);
    if (!ok) {
        rpcLog("无法启动服务进程，错误码 " + std::to_string(GetLastError()));
        return 1;
    }
    CloseHandle(pi.hThread);

    writeState(statePath, pi.dwProcessId, cfg, port);

    // 握手（带 id 的请求；内核回 HostWelcome，本程序无需等待即可继续）
    rpcOut("{\"jsonrpc\":\"2.0\",\"id\":\"hello\",\"method\":\"PluginHello\","
           "\"params\":{\"apiVersion\":1,\"pluginVersion\":\"0.1.0\"}}");
    // 启动成功后上报 HostLog（无需权限）与状态文件并行
    rpcHostLog("info", "服务端已启动：端口 " + std::to_string(port) + "，邀请码 " + cfg.invite);

    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    std::string buffer;
    bool childExited = false;
    bool stopRequested = false;
    bool notified = false;

    while (!childExited && !stopRequested) {
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) {
            childExited = true;
            break;
        }

        if (WaitForSingleObject(hIn, 150) != WAIT_OBJECT_0) continue;

        char chunk[4096];
        DWORD n = 0;
        if (!ReadFile(hIn, chunk, sizeof(chunk), &n, nullptr) || n == 0) {
            stopRequested = true; // 内核关闭了管道
            break;
        }
        buffer.append(chunk, n);

        size_t nl;
        while ((nl = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, nl);
            buffer.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;

            const std::string method = rpcStringField(line, "method");
            const std::string idToken = rpcIdToken(line);

            if (method == "HostShutdown") {
                rpcLog("收到 HostShutdown，停止服务");
                stopRequested = true;
                break;
            }
            if (method == "HostPing") {
                if (!idToken.empty()) {
                    rpcOut("{\"jsonrpc\":\"2.0\",\"id\":" + idToken + ",\"result\":{}}");
                }
                continue;
            }
            if (method == "HostPipelineInvoke") {
                if (!idToken.empty()) {
                    rpcOut("{\"jsonrpc\":\"2.0\",\"id\":" + idToken +
                           ",\"result\":{\"action\":\"pass\"}}");
                }
                continue;
            }
            if (method == "HostWelcome") {
                rpcLog("收到 HostWelcome（握手成功）");
                continue;
            }
            if (method == "HostEvent") {
                const std::string topic = rpcStringField(line, "topic");
                if (topic == "AppReady" && !notified) {
                    notified = true;
                    rpcNotify("TYChat 服务端已就绪",
                              "端口 " + std::to_string(port) + " · 邀请码 " + cfg.invite +
                                  "（「服务端 → 运行状态…」可查看）");
                }
                continue;
            }
            if (!idToken.empty() && !method.empty()) {
                rpcOut("{\"jsonrpc\":\"2.0\",\"id\":" + idToken +
                       ",\"error\":{\"code\":-32601,\"message\":\"未实现\"}}");
            }
        }
    }

    if (WaitForSingleObject(pi.hProcess, 0) != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 2000);
    }
    CloseHandle(pi.hProcess);
    DeleteFileW(statePath.c_str());
    rpcLog(stopRequested ? "已退出（收到停止请求）" : "已退出");
    return 0;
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

    // 规范化，去掉可能残留的 ".\" 之类
    {
        wchar_t full[MAX_PATH] = {0};
        if (GetFullPathNameW(g_exeDir.c_str(), MAX_PATH, full, nullptr) > 0) {
            g_exeDir = full;
        }
    }

    // XPR 插件 RPC 模式（客户端内核通过 stdio 驱动；无控制台交互）
    {
        const char *xprStdio = std::getenv("XPR_STDIO");
        if (xprStdio && std::string(xprStdio) == "rpc") {
            return runRpcMode(g_exeDir + L"\\node\\node.exe", g_exeDir + L"\\server\\hub.js");
        }
    }

    const std::wstring nodeSrc = g_exeDir + L"\\node\\node.exe";
    const std::wstring hubJs = g_exeDir + L"\\server\\hub.js";

    outLine();
    outLine("  ========================================================");
    outLine("                TYChat 服务端 (backend)");
    outLine("  ========================================================");
    outLine("  启动后同网段的同事可以用客户端连上来。");
    outLine("  下面几项直接回车就用方括号里的默认值。");
    outLine();

    if (!fileExists(nodeSrc)) {
        outLine("  [错误] 找不到内置运行时：");
        outLine("         " + narrow(nodeSrc));
        outLine("  请确认安装目录完整（node\\node.exe 存在）。");
        outLine();
        system("pause");
        return 1;
    }

    // 配置与数据库都放在程序目录的 settings\ 下，不再依赖 %APPDATA%
    const std::wstring nodeExe = nodeSrc;
    if (!fileExists(hubJs)) {
        outLine("  [错误] 找不到服务端脚本：");
        outLine("         " + narrow(hubJs));
        outLine("  请确认安装目录完整（server\\hub.js 存在）。");
        outLine();
        system("pause");
        return 1;
    }

    // ---- 配置与状态文件 ----
    //
    // 默认放在程序目录下的 settings\：不依赖 %APPDATA% 的写权限，
    // 便携解压到任意可写目录都能用。（装在 Program Files 时普通用户
    // 写不了程序目录，此时回退到 %APPDATA%\TYChat。）
    std::wstring cfgDir = g_exeDir + L"\\settings";
    bool dirOk = ensureDir(cfgDir) && isDirWritable(cfgDir);

    if (!dirOk) {
        cfgDir = appDataDir() + L"\\TYChat";
        dirOk = ensureDir(cfgDir);
        outLine("  [提示] 程序目录不可写，配置与数据库改放：");
        outLine("         " + narrow(cfgDir));
        outLine();
    }

    const std::wstring cfgPath = cfgDir + L"\\hub.config";
    const std::wstring statePath = cfgDir + L"\\hub.state";
    const std::string defaultDb = narrow(cfgDir + L"\\tychat.db");

    const HubConfig saved = loadConfig(cfgPath);
    bool useSaved = false;

    if (saved.loaded) {
        outLine("  找到上次的配置：");
        outLine("    名称   : " + saved.name);
        outLine("    端口   : " + saved.port);
        outLine("    邀请码 : " + saved.invite);
        outLine("    发现   : " + std::string(saved.isPublic ? "公开" : "私有"));
        outLine("    数据库 : " + saved.db);
        outLine();
        useSaved = askYes("  直接使用这份配置启动？选 n 重新配置", true);
        outLine();
    }

    std::string name;
    std::string portText;
    std::string invite;
    std::string dbPath;
    bool isPublic = true;

    if (useSaved) {
        name = saved.name;
        portText = saved.port;
        invite = saved.invite;
        dbPath = saved.db;
        isPublic = saved.isPublic;
    } else {
        name = ask("  服务端名称", saved.name.empty() ? std::string("TYChat Hub") : saved.name, true);
        portText = ask("  监听端口", saved.port.empty() ? std::string("8418") : saved.port, true);

        const std::string generatedInvite = saved.invite.empty() ? randomInvite() : saved.invite;
        invite = ask("  邀请码（给对方连接用）", generatedInvite, true);

        isPublic = askYes("  允许同网段自动发现？选 n 则只能填 IP 连",
                          saved.loaded ? saved.isPublic : true);

        dbPath = ask("  数据库路径", saved.db.empty() ? defaultDb : saved.db, true);
    }

    // 用户习惯把路径连引号一起贴进来，清掉首尾引号再往下走
    auto stripQuotes = [](std::string &s) {
        if (!s.empty() && (s.front() == '"' || s.front() == '\'')) s.erase(0, 1);
        if (!s.empty() && (s.back() == '"' || s.back() == '\'')) s.pop_back();
    };
    stripQuotes(dbPath);

    // ---- 校验端口 ----
    int port = std::atoi(portText.c_str());
    if (port <= 0 || port > 65535) {
        outLine();
        outLine("  端口无效，改用默认 8418。");
        port = 8418;
    }

    // 数据库目录必须存在，否则 SQLite 只会甩一句 "unable to open database file"
    const std::wstring dbWide = widen(dbPath);
    const size_t dbSlash = dbWide.find_last_of(L"\\/");
    if (dbSlash != std::wstring::npos && dbSlash > 0) {
        const std::wstring dbDir = dbWide.substr(0, dbSlash);
        const int rc = SHCreateDirectoryExW(nullptr, dbDir.c_str(), nullptr);
        if (rc != ERROR_SUCCESS && rc != ERROR_ALREADY_EXISTS) {
            outLine();
            outLine("  [警告] 无法创建数据库目录：");
            outLine("         " + narrow(dbDir) + "（错误码 " + std::to_string(rc) + "）");
            outLine("         服务端可能起不来，建议换一个可写路径。");
        }
    }

    // 记住本次配置，下次启动可以一键复用
    HubConfig cfg;
    cfg.name = name;
    cfg.port = std::to_string(port);
    cfg.invite = invite;
    cfg.db = dbPath;
    cfg.isPublic = isPublic;
    const bool cfgSaved = saveConfig(cfgPath, cfg);
    if (!dirOk || !cfgSaved) {
        outLine();
        outLine("  [提示] 无法保存配置到：" + narrow(cfgDir));
        outLine("         下次启动需要重新填写（不影响本次使用）。");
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

    // 把运行状态写给主程序（「服务端 → 运行状态」会读它）
    writeState(statePath, pi.dwProcessId, cfg, port);

    // 子进程与本进程共用控制台：Ctrl+C 会同时送达，服务端自己的 SIGINT 处理会优雅关闭
    WaitForSingleObject(pi.hProcess, INFINITE);

    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);

    // 服务端已退出，状态文件不再有效
    DeleteFileW(statePath.c_str());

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
