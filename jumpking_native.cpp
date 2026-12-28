// ============================================================================
// Jump King 存档点 - 原生 Win32 C++ 版 (功能与 Python 版 jumpking_exe_src.py 完全一致)
// 编译: g++ -O3 -std=c++17 -mwindows -municode -static -o JumpKing存档点.exe jumpking_native.cpp -luser32 -lgdi32 -lshell32 -lkernel32
// 原理: 权威坐标锚点地址低16位恒为 0x2820，堆段基址随重启变化；定位后写全部稳定副本实现即时瞬移
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <psapi.h>
#include <mmsystem.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <deque>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <chrono>

#pragma comment(lib, "winmm.lib")

// ---------------- 配置与常量 ----------------
static const DWORD PROCESS_ALL = 0x1F0FFF;     // PROCESS_ALL_ACCESS
static const uintptr_t ANCHOR_MASK = 0xFFFF;   // 锚点低16位恒定
static const uintptr_t ANCHOR_LOW = 0x2820;
// 其余 MEM_COMMIT / MEM_PRIVATE / WM_* / VK_* / NIF_* / WS_* / ES_* / SS_* / EM_* / TRANSPARENT 等
// 均由 windows.h 定义，无需重复声明

static std::wstring g_baseDir;
static std::wstring g_cfgFile;
static std::wstring g_logFile;
static const wchar_t* GAME_EXE = L"D:\\steam\\steamapps\\common\\Jump King\\JumpKing.exe";

static const UINT WM_APP_EXIT = WM_USER + 3, WM_APP_RELOC = WM_USER + 4;

inline DWORD RGB2(int r, int g, int b) { return r | (g << 8) | (b << 16); }
static const DWORD C_BG = RGB2(30, 30, 46), C_LOG = RGB2(24, 24, 38);
static const DWORD C_TEXT = RGB2(224, 224, 238), C_MUTED = RGB2(150, 150, 178), C_TITLE = RGB2(122, 162, 247);

// ---------------- 全局状态 ----------------
struct Point { double x, y; std::wstring t; };
struct Config {
    std::vector<uintptr_t> addrs;
    uintptr_t anchor = 0;
    DWORD pid = 0;
    std::vector<Point> points;
    int next_target = 1;
};
static Config g_cfg;
static std::mutex g_cfgMtx;
static std::atomic<bool> g_isAdmin{false};
static std::atomic<bool> g_gameActive{false};
static std::atomic<bool> g_relocBusy{false};
static bool g_hotkeyOK[3] = {false, false, false};
static int g_statF1 = 0, g_statF2 = 0, g_statF3 = 0, g_statErr = 0;
static std::deque<std::wstring> g_events;
static int g_logCount = 0;
static std::wstring g_lastStatus;

static HWND g_hwnd = NULL, g_htitle = NULL, g_hloglabel = NULL, g_hstatus = NULL, g_hlog = NULL;
static HFONT g_fontTitle = NULL, g_fontBody = NULL, g_fontLog = NULL;
static HBRUSH g_brBg = NULL, g_brLog = NULL;
static NOTIFYICONDATAW g_nid;
static bool g_nidAdded = false;

// ---------------- 工具函数 ----------------
static std::wstring nowTime() {
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t buf[32];
    swprintf(buf, 32, L"%02d:%02d:%02d", st.wHour, st.wMinute, st.wSecond);
    return buf;
}
static std::wstring toHex(uintptr_t v) {
    wchar_t buf[32]; swprintf(buf, 32, L"0x%llx", (unsigned long long)v); return buf;
}
static uintptr_t fromHex(const std::string& s) {
    return (uintptr_t)strtoull(s.c_str(), nullptr, 0);
}
static std::string w2a(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}
static std::wstring a2w(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

// ---------------- 提示音 ----------------
static void beep(const char* kind) {
    if (!strcmp(kind, "detect")) { Beep(880, 120); Sleep(60); Beep(1174, 160); }
    else if (!strcmp(kind, "save")) Beep(1046, 90);
    else if (!strcmp(kind, "load")) Beep(660, 110);
    else if (!strcmp(kind, "err")) Beep(220, 260);
    else if (!strcmp(kind, "calib")) { Beep(988, 100); Sleep(50); Beep(1318, 140); }
}

// ---------------- 日志 ----------------
static void appendLogCtrl(const std::wstring& line) {
    if (!g_hlog) return;
    if (g_logCount > 300) {
        int keep = 0;
        std::wstring all;
        for (auto it = g_events.rbegin(); it != g_events.rend() && keep < 200; ++it, ++keep) {
            all = *it + L"\r\n" + all;
        }
        SendMessageW(g_hlog, EM_SETSEL, 0, -1);
        std::wstring buf = all;
        SendMessageW(g_hlog, EM_REPLACESEL, 0, (LPARAM)buf.c_str());
        g_logCount = keep;
    } else {
        SendMessageW(g_hlog, EM_SETSEL, -1, -1);
        std::wstring buf = line + L"\r\n";
        SendMessageW(g_hlog, EM_REPLACESEL, 0, (LPARAM)buf.c_str());
        g_logCount++;
    }
    SendMessageW(g_hlog, EM_SCROLLCARET, 0, 0);
}
static void logMsg(const std::wstring& msg) {
    std::wstring line = nowTime() + L" " + msg;
    g_events.push_back(line);
    if (g_events.size() > 400) g_events.pop_front();
    FILE* f = fopen(w2a(g_logFile).c_str(), "a");
    if (f) { fprintf(f, "%s\n", w2a(line).c_str()); fclose(f); }
    appendLogCtrl(line);
}
static void balloon(const std::wstring& msg) {
    if (!g_nidAdded) return;
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_INFO;
    wcsncpy(n.szInfo, msg.c_str(), 255); n.szInfo[255] = 0;
    wcsncpy(n.szInfoTitle, L"Jump King 存档点", 63); n.szInfoTitle[63] = 0;
    n.dwInfoFlags = 0x1;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}
static void showTip(const wchar_t* tip) {
    if (!g_nidAdded) return;
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_TIP;
    wcsncpy(n.szTip, tip, 127); n.szTip[127] = 0;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

// ---------------- 轻量 JSON 读写（兼容现有配置格式） ----------------
static bool loadCfg() {
    g_cfg = Config();
    FILE* f = fopen(w2a(g_cfgFile).c_str(), "r");
    if (!f) return false;
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
    fclose(f);
    // 解析 addrs/anchor/pid/next_target/points
    auto findKey = [&](const char* key) -> size_t {
        std::string k = std::string("\"") + key + "\"";
        size_t p = s.find(k);
        if (p == std::string::npos) return std::string::npos;
        p = s.find(':', p + k.size());
        if (p == std::string::npos) return std::string::npos;
        return s.find_first_not_of(" \t\r\n", p + 1);
    };
    size_t p;
    if ((p = findKey("anchor")) != std::string::npos && s[p] == '"') {
        size_t e = s.find('"', p + 1);
        if (e != std::string::npos) g_cfg.anchor = fromHex(s.substr(p + 1, e - p - 1));
    }
    if ((p = findKey("pid")) != std::string::npos) g_cfg.pid = (DWORD)strtoul(s.c_str() + p, nullptr, 10);
    if ((p = findKey("next_target")) != std::string::npos) g_cfg.next_target = (int)strtol(s.c_str() + p, nullptr, 10);
    if ((p = findKey("addrs")) != std::string::npos && s[p] == '[') {
        size_t e = s.find(']', p);
        std::string arr = s.substr(p + 1, e - p - 1);
        size_t q = 0;
        while ((q = arr.find('"', q)) != std::string::npos) {
            size_t q2 = arr.find('"', q + 1);
            if (q2 == std::string::npos) break;
            g_cfg.addrs.push_back(fromHex(arr.substr(q + 1, q2 - q - 1)));
            q = q2 + 1;
        }
    }
    if ((p = findKey("points")) != std::string::npos && s[p] == '[') {
        size_t e = s.find(']', p);
        std::string arr = s.substr(p + 1, e - p - 1);
        size_t q = 0;
        while ((q = arr.find('{', q)) != std::string::npos) {
            size_t q2 = arr.find('}', q);
            if (q2 == std::string::npos) break;
            std::string obj = arr.substr(q, q2 - q);
            Point pt{};
            auto gk = [&](const char* k) -> std::string {
                std::string kk = std::string("\"") + k + "\"";
                size_t a = obj.find(kk);
                if (a == std::string::npos) return "";
                a = obj.find(':', a + kk.size());
                if (a == std::string::npos) return "";
                a = obj.find_first_not_of(" \t\r\n", a + 1);
                if (a == std::string::npos) return "";
                if (obj[a] == '"') {
                    size_t b = obj.find('"', a + 1);
                    return obj.substr(a + 1, b - a - 1);
                }
                size_t b = obj.find_first_of(", \t\r\n", a);
                return obj.substr(a, b - a);
            };
            pt.x = atof(gk("x").c_str());
            pt.y = atof(gk("y").c_str());
            pt.t = a2w(gk("t"));
            g_cfg.points.push_back(pt);
            q = q2 + 1;
        }
    }
    return true;
}
static void saveCfg() {
    std::lock_guard<std::mutex> lk(g_cfgMtx);
    FILE* f = fopen(w2a(g_cfgFile).c_str(), "w");
    if (!f) return;
    fprintf(f, "{\n  \"anchor\": \"");
    if (g_cfg.anchor) fprintf(f, "%s", w2a(toHex(g_cfg.anchor)).c_str());
    fprintf(f, "\",\n  \"pid\": %lu,\n  \"next_target\": %d,\n  \"addrs\": [", g_cfg.pid, g_cfg.next_target);
    for (size_t i = 0; i < g_cfg.addrs.size(); ++i) {
        if (i) fprintf(f, ", ");
        fprintf(f, "\"%s\"", w2a(toHex(g_cfg.addrs[i])).c_str());
    }
    fprintf(f, "],\n  \"points\": [");
    for (size_t i = 0; i < g_cfg.points.size(); ++i) {
        if (i) fprintf(f, ", ");
        fprintf(f, "{\"x\": %.6f, \"y\": %.6f, \"t\": \"%s\"}",
                g_cfg.points[i].x, g_cfg.points[i].y, w2a(g_cfg.points[i].t).c_str());
    }
    fprintf(f, "]\n}\n");
    fclose(f);
}

// ---------------- 进程 ----------------
static DWORD findPid() {
    DWORD arr[8192], need = 0;
    EnumProcesses(arr, sizeof(arr), &need);
    for (DWORD i = 0; i < need / sizeof(DWORD); ++i) {
        HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, arr[i]);
        if (!h) continue;
        wchar_t name[256] = {}, path[1024] = {};
        GetModuleBaseNameW(h, NULL, name, 256);
        GetModuleFileNameExW(h, NULL, path, 1024);
        CloseHandle(h);
        std::wstring lname = name, lpath = path;
        for (auto& c : lname) c = towlower(c);
        for (auto& c : lpath) c = towlower(c);
        if (lname == L"jumpking.exe" || lpath.find(L"jump king\\jumpking.exe") != std::wstring::npos)
            return arr[i];
    }
    return 0;
}
static bool isAdmin() {
    BOOL a = FALSE;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID sid = NULL;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0, &sid)) {
        CheckTokenMembership(NULL, sid, &a);
        FreeSid(sid);
    }
    return a != FALSE;
}
static void elevate() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    ShellExecuteW(NULL, L"runas", exe, NULL, NULL, SW_SHOWNORMAL);
}
static void killOldInstances() {
    DWORD mypid = GetCurrentProcessId();
    DWORD arr[8192], need = 0;
    EnumProcesses(arr, sizeof(arr), &need);
    for (DWORD i = 0; i < need / sizeof(DWORD); ++i) {
        if (arr[i] == mypid) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, arr[i]);
        if (!h) continue;
        wchar_t path[1024] = {};
        GetModuleFileNameExW(h, NULL, path, 1024);
        CloseHandle(h);
        std::wstring lp = path;
        for (auto& c : lp) c = towlower(c);
        if (lp.find(L"jumpking存档点") != std::wstring::npos) {
            HANDLE kh = OpenProcess(PROCESS_TERMINATE, FALSE, arr[i]);
            if (kh) { TerminateProcess(kh, 0); CloseHandle(kh); }
        }
    }
    Sleep(400);
}

// ---------------- 内存核心 ----------------
struct Region { uintptr_t base; size_t size; };
static bool readable(DWORD prot) {
    DWORD p = prot & 0xFF;
    return p != 0x01 && !(prot & 0x80000000) && p != 0;
}
static std::vector<Region> regions(HANDLE h) {
    std::vector<Region> out;
    uintptr_t addr = 0;
    MEMORY_BASIC_INFORMATION mbi;
    while (addr < 0x00007FFFFFFF0000ULL) {
        if (!VirtualQueryEx(h, (LPCVOID)addr, &mbi, sizeof(mbi))) break;
        uintptr_t base = (uintptr_t)mbi.BaseAddress;
        size_t size = mbi.RegionSize;
        if (size == 0) break;
        if (mbi.State == MEM_COMMIT && readable(mbi.Protect) && mbi.Type == MEM_PRIVATE)
            out.push_back({base, size});
        addr = base + size;
    }
    return out;
}
static bool readMem(HANDLE h, uintptr_t addr, void* buf, size_t size) {
    SIZE_T n = 0;
    return ReadProcessMemory(h, (LPCVOID)addr, buf, size, &n) && n == size;
}
static bool writeMem(HANDLE h, uintptr_t addr, const void* buf, size_t size) {
    SIZE_T n = 0;
    return WriteProcessMemory(h, (LPVOID)addr, buf, size, &n) && n == size;
}
static bool rdXY(HANDLE h, uintptr_t addr, float& x, float& y) {
    float f[2];
    if (!readMem(h, addr, f, 8)) return false;
    x = f[0]; y = f[1];
    return true;
}
static inline bool plausible(float x, float y) {
    return std::isfinite(x) && std::isfinite(y) && x > 1 && x < 500 &&
           y > -60000 && y < 600 && fabsf(y) > 10;
}
static bool writeXY(HANDLE h, uintptr_t addr, float x, float y) {
    float f[2] = {x, y};
    return writeMem(h, addr, f, 8);
}

// 找锚点：低16位恒为 0x2820，步长 0x10000，稳定校验
static std::vector<std::pair<uintptr_t, std::pair<float, float>>> findAnchors(HANDLE h) {
    std::vector<std::pair<uintptr_t, std::pair<float, float>>> hits;
    auto rs = regions(h);
    for (auto& r : rs) {
        uintptr_t rem = (ANCHOR_LOW - (r.base & ANCHOR_MASK)) & ANCHOR_MASK;
        for (uintptr_t off = rem; off + 8 <= r.size; off += (ANCHOR_MASK + 1)) {
            uintptr_t addr = r.base + off;
            float x, y;
            if (rdXY(h, addr, x, y) && plausible(x, y))
                hits.push_back({addr, {x, y}});
        }
    }
    std::vector<std::pair<uintptr_t, std::pair<float, float>>> stable;
    for (auto& e : hits) {
        bool ok = true;
        for (int k = 0; k < 2; ++k) {
            Sleep(30);
            float x2, y2;
            if (!rdXY(h, e.first, x2, y2) ||
                fabsf(x2 - e.second.first) > 0.5f || fabsf(y2 - e.second.second) > 0.5f) {
                ok = false; break;
            }
        }
        if (ok) stable.push_back(e);
    }
    return stable;
}

// 精确搜索所有等于 val 的相邻 float 对地址（8字节模式，C++ 级速度）
static std::vector<uintptr_t> searchValue(HANDLE h, float tx, float ty) {
    uint8_t pat[8];
    memcpy(pat, &tx, 4); memcpy(pat + 4, &ty, 4);
    std::vector<uintptr_t> hits;
    const size_t chunk = 8 * 1024 * 1024;
    std::vector<uint8_t> buf(chunk);
    auto rs = regions(h);
    for (auto& r : rs) {
        for (size_t cbase = r.base; cbase < r.base + r.size; cbase += chunk) {
            size_t clen = std::min(chunk, r.base + r.size - cbase);
            SIZE_T n = 0;
            if (!ReadProcessMemory(h, (LPCVOID)cbase, buf.data(), clen, &n) || n < 8) continue;
            // 按4字节对齐扫描
            for (size_t i = 0; i + 8 <= n; i += 4) {
                if (memcmp(buf.data() + i, pat, 8) == 0)
                    hits.push_back(cbase + i);
            }
        }
    }
    return hits;
}
// 稳定副本筛选
static std::vector<uintptr_t> stableSubset(HANDLE h, const std::vector<uintptr_t>& addrs,
                                           float tx, float ty, int times = 8) {
    std::vector<int> sc(addrs.size(), 0);
    for (int t = 0; t < times; ++t) {
        for (size_t i = 0; i < addrs.size(); ++i) {
            float x, y;
            if (rdXY(h, addrs[i], x, y) && fabsf(x - tx) < 1 && fabsf(y - ty) < 1)
                sc[i]++;
        }
        Sleep(50);
    }
    std::vector<uintptr_t> out;
    for (size_t i = 0; i < addrs.size(); ++i)
        if (sc[i] >= times - 1) out.push_back(addrs[i]);
    std::sort(out.begin(), out.end());
    return out;
}
// 读权威坐标（优先锚点）
static bool readPlayerXY(HANDLE h, float& ox, float& oy) {
    uintptr_t anchor = g_cfg.anchor;
    std::vector<uintptr_t> cand;
    if (anchor) cand.push_back(anchor);
    else if (!g_cfg.addrs.empty()) cand.push_back(g_cfg.addrs[0]);
    for (uintptr_t a : cand) {
        for (int k = 0; k < 5; ++k) {
            float x, y;
            if (rdXY(h, a, x, y) && plausible(x, y)) { ox = x; oy = y; return true; }
            Sleep(40);
        }
    }
    return false;
}
// 核心定位：等站定 -> 锚点 -> 搜副本 -> 稳定 -> 存配置
static bool doLocate(std::wstring& msg) {
    DWORD pid = findPid();
    if (!pid) { msg = L"游戏未运行"; return false; }
    HANDLE h = OpenProcess(PROCESS_ALL, FALSE, pid);
    if (!h) { msg = L"无法打开游戏进程"; return false; }
    uintptr_t anchor = 0; float vx = 0, vy = 0;
    for (int attempt = 0; attempt < 30; ++attempt) {
        auto found = findAnchors(h);
        if (!found.empty()) {
            anchor = found[0].first; vx = found[0].second.first; vy = found[0].second.second;
            float x2, y2;
            if (rdXY(h, anchor, x2, y2) && fabsf(x2 - vx) < 0.01f && fabsf(y2 - vy) < 0.01f)
                break;
            anchor = 0;
        }
        Sleep(200);
    }
    if (!anchor) { CloseHandle(h); msg = L"未找到权威坐标锚点（请先进游戏画面再按F3）"; return false; }
    auto hits = searchValue(h, vx, vy);
    auto stable = stableSubset(h, hits, vx, vy, 8);
    if (std::find(stable.begin(), stable.end(), anchor) == stable.end())
        stable.push_back(anchor);
    // 锚点排第一
    std::vector<uintptr_t> finalAddrs;
    finalAddrs.push_back(anchor);
    for (uintptr_t a : stable) if (a != anchor) finalAddrs.push_back(a);
    CloseHandle(h);
    {
        std::lock_guard<std::mutex> lk(g_cfgMtx);
        g_cfg.addrs = finalAddrs;
        g_cfg.anchor = anchor;
        g_cfg.pid = pid;
    }
    saveCfg();
    wchar_t buf[128];
    swprintf(buf, 128, L"锁定 %d 处副本  坐标(%.1f, %.1f)", (int)finalAddrs.size(), vx, vy);
    msg = buf;
    return true;
}

static void relocateAsync() {
    if (g_relocBusy.exchange(true)) return;
    std::thread([]{
        std::wstring msg;
        bool ok = doLocate(msg);
        if (ok) { beep("calib"); logMsg(L"坐标定位成功: " + msg); balloon(L"坐标已自动锁定，F1/F2 可用"); }
        else { beep("err"); logMsg(L"坐标定位失败: " + msg); balloon(L"坐标未锁定: " + msg); }
        g_relocBusy.store(false);
        if (g_hwnd) PostMessageW(g_hwnd, WM_APP_RELOC, 0, 0);
    }).detach();
}

// ---------------- 存档点状态机 ----------------
static void doSave() {
    DWORD pid = findPid();
    if (!pid) { beep("err"); balloon(L"游戏未运行"); logMsg(L"F1 失败：游戏未运行"); return; }
    HANDLE h = OpenProcess(PROCESS_ALL, FALSE, pid);
    if (!h) { beep("err"); balloon(L"游戏未运行"); logMsg(L"F1 失败：OpenProcess 失败"); return; }
    std::vector<uintptr_t> addrs;
    { std::lock_guard<std::mutex> lk(g_cfgMtx); addrs = g_cfg.addrs; }
    if (addrs.empty()) { CloseHandle(h); beep("err"); balloon(L"坐标未锁定，正在定位..."); logMsg(L"F1 失败：地址未锁定"); relocateAsync(); return; }
    float x, y;
    bool ok = readPlayerXY(h, x, y);
    CloseHandle(h);
    if (!ok) { beep("err"); balloon(L"坐标读取失败，请按 F3 校准"); logMsg(L"F1 失败：坐标异常"); return; }
    {
        std::lock_guard<std::mutex> lk(g_cfgMtx);
        if (g_cfg.points.size() >= 2) g_cfg.points.erase(g_cfg.points.begin());
        g_cfg.points.push_back({x, y, nowTime()});
        g_cfg.next_target = (int)g_cfg.points.size() - 1;
    }
    saveCfg();
    beep("save");
    wchar_t buf[128];
    swprintf(buf, 128, L"F1 存点%d: (%.1f, %.1f)", (int)g_cfg.points.size(), x, y);
    logMsg(buf);
    swprintf(buf, 128, L"已存点 %d: (%.1f, %.1f)", (int)g_cfg.points.size(), x, y);
    balloon(buf);
}
static void doLoad() {
    std::vector<Point> pts;
    int idx;
    { std::lock_guard<std::mutex> lk(g_cfgMtx); pts = g_cfg.points; idx = g_cfg.next_target; }
    if (pts.empty()) { beep("err"); balloon(L"还没有存档点，先按 F1"); logMsg(L"F2 失败：无打点"); return; }
    DWORD pid = findPid();
    if (!pid) { beep("err"); balloon(L"游戏未运行"); logMsg(L"F2 失败：游戏未运行"); return; }
    HANDLE h = OpenProcess(PROCESS_ALL, FALSE, pid);
    if (!h) { beep("err"); balloon(L"游戏未运行"); return; }
    std::vector<uintptr_t> addrs;
    { std::lock_guard<std::mutex> lk(g_cfgMtx); addrs = g_cfg.addrs; }
    if (addrs.empty()) { CloseHandle(h); beep("err"); balloon(L"坐标未锁定，请按 F3"); return; }
    if (idx >= (int)pts.size()) idx = (int)pts.size() - 1;
    Point p = pts[idx];
    for (uintptr_t a : addrs) writeXY(h, a, (float)p.x, (float)p.y);
    CloseHandle(h);
    {
        std::lock_guard<std::mutex> lk(g_cfgMtx);
        g_cfg.next_target = (pts.size() >= 2) ? (1 - idx) : 0;
    }
    saveCfg();
    beep("load");
    wchar_t buf[128];
    swprintf(buf, 128, L"F2 回到点%d: (%.1f, %.1f)", idx + 1, p.x, p.y);
    logMsg(buf);
    balloon(buf);
}
static void doRescan() {
    if (!findPid()) { beep("err"); balloon(L"游戏未运行"); logMsg(L"F3 失败：游戏未运行"); return; }
    logMsg(L"F3 正在重新定位坐标...");
    relocateAsync();
}

// ---------------- 界面 ----------------
static std::wstring buildStatusText() {
    DWORD pid = findPid();
    wchar_t hk[128];
    swprintf(hk, 128, L"F1:%s   F2:%s   F3:%s",
             g_hotkeyOK[0] ? L"OK" : L"被占用",
             g_hotkeyOK[1] ? L"OK" : L"被占用",
             g_hotkeyOK[2] ? L"OK" : L"被占用");
    std::wstring s;
    s += std::wstring(L"运行模式 : ") + (g_isAdmin.load() ? L"管理员" : L"普通用户（建议管理员运行）") + L"\r\n";
    wchar_t pbuf[64];
    if (pid) swprintf(pbuf, 64, L"运行中  PID=%lu", pid); else swprintf(pbuf, 64, L"未运行 · 待机等待游戏");
    s += std::wstring(L"游戏进程 : ") + pbuf + L"\r\n";
    s += std::wstring(L"热键注册 : ") + hk + L"\r\n";
    swprintf(pbuf, 64, L"F1=%d   F2=%d   F3=%d   异常=%d", g_statF1, g_statF2, g_statF3, g_statErr);
    s += std::wstring(L"触发次数 : ") + pbuf + L"\r\n\r\n";
    s += L"存档方式 : 内存即时读写（F2 瞬移，无需重启游戏）\r\n";
    std::vector<uintptr_t> addrs;
    { std::lock_guard<std::mutex> lk(g_cfgMtx); addrs = g_cfg.addrs; }
    wchar_t abuf[64];
    if (!addrs.empty()) swprintf(abuf, 64, L"已锁定 %d 处副本", (int)addrs.size());
    else swprintf(abuf, 64, L"未锁定（自动定位中）");
    s += std::wstring(L"坐标定位 : ") + abuf + L"\r\n";
    HANDLE h = pid ? OpenProcess(PROCESS_ALL, FALSE, pid) : NULL;
    float cx = 0, cy = 0;
    bool cok = h && readPlayerXY(h, cx, cy);
    if (h) CloseHandle(h);
    if (cok) swprintf(pbuf, 64, L"(%.3f, %.3f)", cx, cy); else swprintf(pbuf, 64, L"读取失败");
    s += std::wstring(L"当前坐标 : ") + pbuf + L"\r\n\r\n";
    std::vector<Point> pts; int nt;
    { std::lock_guard<std::mutex> lk(g_cfgMtx); pts = g_cfg.points; nt = g_cfg.next_target; }
    if (pts.empty()) s += L"存档点   : 空（按 F1 打点）";
    else {
        for (size_t i = 0; i < pts.size(); ++i) {
            wchar_t pb[128];
            swprintf(pb, 128, L"    点%d: (%.1f, %.1f)  %s%s", (int)i + 1, pts[i].x, pts[i].y,
                     pts[i].t.c_str(), ((int)i == nt) ? L"  <- 下次F2" : L"");
            s += pb;
            if (i + 1 < pts.size()) s += L"\r\n";
        }
    }
    return s;
}
static void refreshStatus() {
    std::wstring txt = buildStatusText();
    if (txt != g_lastStatus && g_hstatus) {
        g_lastStatus = txt;
        SetWindowTextW(g_hstatus, txt.c_str());
    }
}

static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    try {
        if (msg == WM_HOTKEY) {
            int fid = (int)wparam;
            if (fid == 1) { g_statF1++; doSave(); }
            else if (fid == 2) { g_statF2++; doLoad(); }
            else if (fid == 3) { g_statF3++; doRescan(); }
            refreshStatus();
            return 0;
        } else if (msg == WM_CTLCOLORSTATIC) {
            HDC dc = (HDC)wparam;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, (HWND)lparam == g_htitle ? C_TITLE :
                              (HWND)lparam == g_hloglabel ? C_MUTED : C_TEXT);
            return (LRESULT)g_brBg;
        } else if (msg == WM_CTLCOLOREDIT) {
            HDC dc = (HDC)wparam;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, C_TEXT);
            SetBkColor(dc, C_LOG);
            return (LRESULT)g_brLog;
        } else if (msg == WM_USER + 1) {
            if (lparam == WM_RBUTTONUP) {
                POINT pt; GetCursorPos(&pt);
                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING, 1, L"校准 (F3)");
                AppendMenuW(menu, MF_STRING, 2, L"清空存档点");
                AppendMenuW(menu, MF_STRING, 3, L"退出");
                SetForegroundWindow(hwnd);
                UINT cmd = TrackPopupMenu(menu, TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd, NULL);
                DestroyMenu(menu);
                if (cmd == 1) { g_statF3++; doRescan(); }
                else if (cmd == 2) {
                    { std::lock_guard<std::mutex> lk(g_cfgMtx); g_cfg.points.clear(); g_cfg.next_target = 1; }
                    saveCfg(); logMsg(L"已清空存档点"); refreshStatus();
                } else if (cmd == 3) PostMessageW(hwnd, WM_APP_EXIT, 0, 0);
            }
            return 0;
        } else if (msg == WM_APP_EXIT || msg == WM_APP_RELOC || msg == WM_DESTROY || msg == 0x0012) {
            if (msg == WM_APP_EXIT || msg == WM_DESTROY || msg == 0x0012) {
                if (g_nidAdded) { Shell_NotifyIconW(NIM_DELETE, &g_nid); g_nidAdded = false; }
                for (int i = 1; i <= 3; ++i) UnregisterHotKey(hwnd, i);
                PostQuitMessage(0);
            } else if (msg == WM_APP_RELOC) refreshStatus();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    } catch (...) {
        g_statErr++;
        logMsg(L"窗口异常");
        return 0;
    }
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    // 基准目录 = exe 所在目录
    wchar_t exePath[MAX_PATH];
    GetModuleFileNameW(NULL, exePath, MAX_PATH);
    g_baseDir = exePath;
    size_t slash = g_baseDir.find_last_of(L"\\/");
    g_baseDir = g_baseDir.substr(0, slash);
    g_cfgFile = g_baseDir + L"\\jumpking_exe_cfg.json";
    g_logFile = g_baseDir + L"\\jumpking_exe.log";

    g_isAdmin.store(isAdmin());
    if (!g_isAdmin.load()) { MessageBeep(MB_ICONWARNING); elevate(); return 0; }

    killOldInstances();

    // 单实例保护
    HANDLE hMutex = CreateMutexW(NULL, FALSE, L"Global\\JumpKingSavePointSingletonV3");
    if (GetLastError() == ERROR_ALREADY_EXISTS) { MessageBeep(MB_ICONHAND); return 0; }

    loadCfg();

    // 注册窗口类
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wndProc;
    wc.hInstance = hInst;
    wc.hbrBackground = g_brBg = CreateSolidBrush(C_BG);
    wc.lpszClassName = L"JumpKingDebugWnd3";
    RegisterClassExW(&wc);

    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int ww = 600, wh = 640;
    g_hwnd = CreateWindowExW(0, L"JumpKingDebugWnd3", L"Jump King 存档点  [DEBUG]",
                             WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                             std::max(0, sw - ww - 30), 40, ww, wh, NULL, NULL, hInst, NULL);
    g_fontTitle = CreateFontW(-20, 0, 0, 0, 700, 0, 0, 0, 1, 0, 0, 0, 0, L"Microsoft YaHei");
    g_fontBody = CreateFontW(-15, 0, 0, 0, 400, 0, 0, 0, 1, 0, 0, 0, 0, L"Consolas");
    g_fontLog = CreateFontW(-14, 0, 0, 0, 400, 0, 0, 0, 1, 0, 0, 0, 0, L"Consolas");
    g_brLog = CreateSolidBrush(C_LOG);

    g_htitle = CreateWindowExW(0, L"Static", L"Jump King 存档点  [DEBUG]",
                               WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                               16, 12, 560, 30, g_hwnd, NULL, hInst, NULL);
    SendMessageW(g_htitle, WM_SETFONT, (WPARAM)g_fontTitle, 1);
    g_hstatus = CreateWindowExW(0, L"Static", L"",
                                WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                                16, 48, 560, 215, g_hwnd, NULL, hInst, NULL);
    SendMessageW(g_hstatus, WM_SETFONT, (WPARAM)g_fontBody, 1);
    g_hloglabel = CreateWindowExW(0, L"Static", L"事件日志（滚轮 / 拖动滚动条查看历史，右键托盘退出）",
                                  WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                                  16, 272, 560, 24, g_hwnd, NULL, hInst, NULL);
    SendMessageW(g_hloglabel, WM_SETFONT, (WPARAM)g_fontBody, 1);
    g_hlog = CreateWindowExW(0, L"Edit", L"",
                             WS_CHILD | WS_VISIBLE | WS_VSCROLL |
                             ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_LEFT,
                             16, 300, 560, 316, g_hwnd, NULL, hInst, NULL);
    SendMessageW(g_hlog, WM_SETFONT, (WPARAM)g_fontLog, 1);
    SendMessageW(g_hlog, EM_SETLIMITTEXT, 0, 0);

    memset(&g_nid, 0, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hwnd; g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_USER + 1;
    g_nid.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wcscpy(g_nid.szTip, L"Jump King 存档点  F1存/F2回");
    g_nidAdded = Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE;

    // 热键注册
    int vk[3] = {VK_F1, VK_F2, VK_F3};
    for (int i = 0; i < 3; ++i) g_hotkeyOK[i] = RegisterHotKey(g_hwnd, i + 1, 0, vk[i]) != FALSE;
    if (!g_hotkeyOK[0] || !g_hotkeyOK[1] || !g_hotkeyOK[2]) {
        killOldInstances();
        for (int i = 0; i < 3; ++i)
            if (!g_hotkeyOK[i]) g_hotkeyOK[i] = RegisterHotKey(g_hwnd, i + 1, 0, vk[i]) != FALSE;
    }
    wchar_t hkstr[96];
    swprintf(hkstr, 96, L"启动完成  权限=管理员  热键={1:%s, 2:%s, 3:%s}",
             g_hotkeyOK[0] ? L"True" : L"False",
             g_hotkeyOK[1] ? L"True" : L"False",
             g_hotkeyOK[2] ? L"True" : L"False");
    logMsg(hkstr);
    if (!g_hotkeyOK[0] || !g_hotkeyOK[1] || !g_hotkeyOK[2])
        balloon(L"热键仍被占用，请手动关闭旧的存档点程序后重启本工具");

    refreshStatus();
    g_gameActive.store(findPid() != 0);
    if (g_gameActive.load()) { beep("detect"); logMsg(L"检测到游戏已在运行，自动定位坐标..."); relocateAsync(); }

    MSG msg;
    double lastCheck = 0, lastRefresh = 0, lastRetry = 0;
    DWORD lastPid = findPid();
    auto now = []{ return (double)GetTickCount64() / 1000.0; };
    while (true) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto done;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        double t = now();
        if (t - lastCheck > 1.0) {
            lastCheck = t;
            DWORD pid = findPid();
            bool running = pid != 0;
            if (running && !g_gameActive.load()) {
                g_gameActive.store(true); beep("detect"); logMsg(L"检测到游戏启动，自动定位坐标...");
                showTip(L"Jump King 存档点  F1存 / F2回");
                relocateAsync();
            } else if (!running && g_gameActive.load()) {
                g_gameActive.store(false); logMsg(L"游戏已退出，待机");
                showTip(L"Jump King 存档点  · 待机等待游戏");
            } else if (running && pid != lastPid) {
                wchar_t b[96]; swprintf(b, 96, L"游戏重启 PID %lu->%lu，重新定位坐标...", lastPid, pid);
                logMsg(b);
                relocateAsync();
            }
            lastPid = pid;
            refreshStatus();
        }
        if (g_gameActive.load() && t - lastRetry > 3.0 && !g_relocBusy.load()) {
            lastRetry = t;
            DWORD pid = findPid();
            if (pid) {
                HANDLE h = OpenProcess(PROCESS_ALL, FALSE, pid);
                bool okAnchor = false;
                if (h) {
                    uintptr_t anc = g_cfg.anchor;
                    float x, y;
                    okAnchor = anc && rdXY(h, anc, x, y) && plausible(x, y);
                    CloseHandle(h);
                }
                if (!okAnchor) relocateAsync();
            }
        }
        if (t - lastRefresh > 0.5) { lastRefresh = t; refreshStatus(); }
        Sleep(50);
    }
done:
    return 0;
}
