// ============================================================================
// aSWMultiplexer CSV Builder (GUI)
//
// Native Win32 + common controls: no runtime dependencies, builds with Visual
// Studio or MinGW. The engine (builder.cpp) runs the same routing and compile
// planning as the DLL, on a Mod Organizer 2 profile or a standalone install.
// ============================================================================

#include "pch.h"
#include "builder.hpp"
#include "log.hpp"
#include "utils.hpp"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "advapi32.lib")
#endif

namespace fs = std::filesystem;

namespace
{
    // ------------------------------------------------------------------
    // IDs and messages
    // ------------------------------------------------------------------
    enum : int {
        IDC_KIND_MO2 = 100, IDC_KIND_STD, IDC_MO2_LABEL, IDC_MO2_INSTANCE, IDC_MO2_BROWSE, IDC_PROFILE_LABEL,
        IDC_MO2_PROFILE, IDC_GAME_LABEL, IDC_GAME, IDC_GAME_BROWSE, IDC_GAME_DETECT, IDC_OUT_LABEL, IDC_OUTPUT,
        IDC_OUTPUT_BROWSE, IDC_OUTPUT_OPEN, IDC_SCAN, IDC_APPLY, IDC_RESTORE, IDC_FILTER, IDC_SUMMARY, IDC_SETUPSTATUS,
        IDC_PROGRESS, IDC_LIST, IDC_LOG, IDC_SETUP_GROUP,
    };
    constexpr UINT WM_APP_LOG = WM_APP + 1;
    constexpr UINT WM_APP_SCANDONE = WM_APP + 2;
    constexpr UINT WM_APP_APPLYDONE = WM_APP + 3;

    // ------------------------------------------------------------------
    // State
    // ------------------------------------------------------------------
    HWND g_wnd = nullptr;
    HFONT g_font = nullptr, g_bold = nullptr;
    int g_dpi = 96;
    builder::Preview g_preview;
    std::vector<int> g_visible;          // row indices shown in the list
    int g_sortColumn = 0;
    bool g_sortAscending = true;
    bool g_populating = false;
    std::atomic<bool> g_scanning{ false };
    std::vector<mo2::Instance> g_instances;

    int S(int px) { return MulDiv(px, g_dpi, 96); }
    HWND Ctl(int id) { return GetDlgItem(g_wnd, id); }

    // ------------------------------------------------------------------
    // Text helpers
    // ------------------------------------------------------------------
    std::wstring W(const std::string& s)
    {
        if (s.empty())
            return {};
        int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), -1, nullptr, 0);
        UINT cp = CP_UTF8;
        if (n <= 0) {   // not UTF-8: plugin names from plugins.txt can be ANSI
            cp = CP_ACP;
            n = MultiByteToWideChar(cp, 0, s.c_str(), -1, nullptr, 0);
        }
        std::wstring w(static_cast<std::size_t>(n), L'\0');
        MultiByteToWideChar(cp, 0, s.c_str(), -1, &w[0], n);
        w.resize(static_cast<std::size_t>(n) - 1);
        return w;
    }

    std::string U8(const std::wstring& w)
    {
        if (w.empty())
            return {};
        int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string s(static_cast<std::size_t>(n), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
        s.resize(static_cast<std::size_t>(n) - 1);
        return s;
    }

    std::wstring GetText(int id)
    {
        HWND h = Ctl(id);
        std::wstring s(static_cast<std::size_t>(GetWindowTextLengthW(h)) + 1, L'\0');
        GetWindowTextW(h, &s[0], static_cast<int>(s.size()));
        s.resize(wcslen(s.c_str()));
        return s;
    }

    void SetText(int id, const std::wstring& s) { SetWindowTextW(Ctl(id), s.c_str()); }

    void AppendLog(const std::wstring& line)
    {
        HWND log = Ctl(IDC_LOG);
        const int len = GetWindowTextLengthW(log);
        if (len > 200000) {   // keep the box responsive
            SendMessageW(log, EM_SETSEL, 0, 100000);
            SendMessageW(log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
        }
        SendMessageW(log, EM_SETSEL, static_cast<WPARAM>(-1), static_cast<LPARAM>(-1));
        std::wstring l = line + L"\r\n";
        SendMessageW(log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(l.c_str()));
    }

    void LogSink(const char* line)
    {
        if (g_wnd)
            PostMessageW(g_wnd, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(new std::wstring(W(line))));
    }

    // ------------------------------------------------------------------
    // Paths, settings, detection
    // ------------------------------------------------------------------
    fs::path KnownFolder(const KNOWNFOLDERID& id)
    {
        PWSTR p = nullptr;
        fs::path out;
        if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p)
            out = p;
        CoTaskMemFree(p);
        return out;
    }

    fs::path ExeDir()
    {
        wchar_t buf[MAX_PATH * 2];
        GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
        return fs::path(buf).parent_path();
    }

    fs::path SettingsFile() { return ExeDir() / "csvbuilder_gui.ini"; }

    std::wstring LoadSetting(const wchar_t* key)
    {
        wchar_t buf[2048] = {};
        GetPrivateProfileStringW(L"CSVBuilder", key, L"", buf, static_cast<DWORD>(std::size(buf)), SettingsFile().c_str());
        return buf;
    }

    void SaveSetting(const wchar_t* key, const std::wstring& v)
    {
        WritePrivateProfileStringW(L"CSVBuilder", key, v.c_str(), SettingsFile().c_str());
    }

    std::wstring RegString(HKEY root, const wchar_t* key, const wchar_t* value)
    {
        wchar_t buf[MAX_PATH * 2] = {};
        DWORD size = sizeof(buf);
        if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS)
            return buf;
        return {};
    }

    // Registry (Bethesda / GOG / Steam) and Steam library folders.
    fs::path DetectGame()
    {
        std::error_code ec;
        auto ok = [&](const fs::path& p) { return !p.empty() && fs::is_regular_file(p / "Fallout4.exe", ec); };

        for (const wchar_t* key : { L"SOFTWARE\\WOW6432Node\\Bethesda Softworks\\Fallout4", L"SOFTWARE\\Bethesda Softworks\\Fallout4" }) {
            fs::path p = RegString(HKEY_LOCAL_MACHINE, key, L"installed path");
            if (ok(p))
                return p;
        }
        for (const wchar_t* key : { L"SOFTWARE\\WOW6432Node\\GOG.com\\Games\\1998527297", L"SOFTWARE\\GOG.com\\Games\\1998527297" }) {
            fs::path p = RegString(HKEY_LOCAL_MACHINE, key, L"path");
            if (ok(p))
                return p;
        }

        fs::path steam = RegString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
        if (!steam.empty()) {
            std::vector<fs::path> libraries{ steam };
            std::ifstream vdf(steam / "steamapps" / "libraryfolders.vdf");
            std::string line;
            while (std::getline(vdf, line)) {
                auto k = line.find("\"path\"");
                if (k == std::string::npos)
                    continue;
                auto a = line.find('"', k + 6), b = line.rfind('"');
                if (a == std::string::npos || b <= a)
                    continue;
                std::string v;
                for (std::size_t i = a + 1; i < b; ++i) {
                    if (line[i] == '\\' && i + 1 < b && line[i + 1] == '\\')
                        ++i;
                    v.push_back(line[i]);
                }
                libraries.push_back(fs::u8path(v));
            }
            for (const auto& lib : libraries)
                if (ok(lib / "steamapps" / "common" / "Fallout 4"))
                    return lib / "steamapps" / "common" / "Fallout 4";
        }
        return {};
    }

    fs::path PickFolder(const wchar_t* title)
    {
        fs::path out;
        IFileOpenDialog* dlg = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
            DWORD opts = 0;
            dlg->GetOptions(&opts);
            dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
            dlg->SetTitle(title);
            if (SUCCEEDED(dlg->Show(g_wnd))) {
                IShellItem* item = nullptr;
                if (SUCCEEDED(dlg->GetResult(&item))) {
                    PWSTR p = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
                        out = p;
                        CoTaskMemFree(p);
                    }
                    item->Release();
                }
            }
            dlg->Release();
        }
        return out;
    }

    bool IsMo2() { return SendMessageW(Ctl(IDC_KIND_MO2), BM_GETCHECK, 0, 0) == BST_CHECKED; }

    fs::path CurrentInstance()
    {
        const int sel = static_cast<int>(SendMessageW(Ctl(IDC_MO2_INSTANCE), CB_GETCURSEL, 0, 0));
        const std::wstring text = GetText(IDC_MO2_INSTANCE);
        if (sel >= 0 && sel < static_cast<int>(g_instances.size()) && text == W(g_instances[sel].name))
            return g_instances[sel].dir;
        return fs::path(text);   // a typed / browsed portable instance folder
    }

    builder::Config CurrentConfig()
    {
        builder::Config c;
        c.kind = IsMo2() ? builder::InstallKind::ModOrganizer2 : builder::InstallKind::Standalone;
        c.mo2Instance = CurrentInstance();
        c.mo2Profile = U8(GetText(IDC_MO2_PROFILE));
        c.gamePath = fs::path(GetText(IDC_GAME));
        c.outputDir = fs::path(GetText(IDC_OUTPUT));
        c.localAppData = KnownFolder(FOLDERID_LocalAppData);
        c.documentsFallout4 = KnownFolder(FOLDERID_Documents) / "My Games" / "Fallout4";
        return c;
    }

    void UpdateOutputCue()
    {
        std::string err;
        fs::path def = builder::DefaultOutputDir(CurrentConfig(), &err);
        std::wstring cue = def.empty() ? L"(choose a setup above)" : L"Default: " + def.wstring();
        SendMessageW(Ctl(IDC_OUTPUT), EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue.c_str()));
    }

    void LoadProfiles(const std::wstring& select)
    {
        HWND combo = Ctl(IDC_MO2_PROFILE);
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        mo2::Setup setup;
        const std::string err = mo2::Load(CurrentInstance(), setup);
        if (!err.empty()) {
            if (IsMo2() && !GetText(IDC_MO2_INSTANCE).empty())
                AppendLog(L"MO2: " + W(err));
            UpdateOutputCue();
            return;
        }
        int pick = 0;
        for (std::size_t i = 0; i < setup.profiles.size(); ++i) {
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(W(setup.profiles[i]).c_str()));
            const std::wstring name = W(setup.profiles[i]);
            if ((!select.empty() && name == select) || (select.empty() && setup.profiles[i] == setup.selectedProfile))
                pick = static_cast<int>(i);
        }
        SendMessageW(combo, CB_SETCURSEL, pick, 0);
        SetText(IDC_GAME, setup.gamePath.wstring());
        UpdateOutputCue();
    }

    void UpdateKindControls()
    {
        const bool mo2 = IsMo2();
        for (int id : { IDC_MO2_INSTANCE, IDC_MO2_BROWSE, IDC_MO2_PROFILE, IDC_MO2_LABEL, IDC_PROFILE_LABEL })
            EnableWindow(Ctl(id), mo2);
        for (int id : { IDC_GAME, IDC_GAME_BROWSE, IDC_GAME_DETECT })
            EnableWindow(Ctl(id), !mo2);   // MO2 reads the game folder from the instance
        UpdateOutputCue();
    }

    // ------------------------------------------------------------------
    // List
    // ------------------------------------------------------------------
    const wchar_t* StatusText(builder::Status s)
    {
        switch (s) {
        case builder::Status::Compiles: return L"Compiled by setup";
        case builder::Status::Stays:    return L"Stays";
        default:                        return L"Not routed";
        }
    }

    std::wstring CellText(const builder::Row& r, int col)
    {
        switch (col) {
        case 0: return W(r.index);
        case 1: return W(r.plugin);
        case 2: return W(r.category);
        case 3: return r.status == builder::Status::NotRouted ? L"" : std::to_wstring(r.newRecords);
        case 4: return r.status == builder::Status::NotRouted ? L"" : std::to_wstring(r.overrides);
        case 5: return W(r.dummy);
        case 6: return std::wstring(StatusText(r.status)) + (r.status == builder::Status::Compiles ? L"" : L": " + W(r.reason));
        }
        return {};
    }

    void SortVisible()
    {
        const auto& rows = g_preview.rows;
        std::stable_sort(g_visible.begin(), g_visible.end(), [&](int a, int b) {
            const auto& x = rows[a];
            const auto& y = rows[b];
            int c = 0;
            switch (g_sortColumn) {
            case 0: c = a < b ? -1 : (a > b ? 1 : 0); break;   // load order
            case 3: c = x.newRecords < y.newRecords ? -1 : (x.newRecords > y.newRecords ? 1 : 0); break;
            case 4: c = x.overrides < y.overrides ? -1 : (x.overrides > y.overrides ? 1 : 0); break;
            default: c = _wcsicmp(CellText(x, g_sortColumn).c_str(), CellText(y, g_sortColumn).c_str());
            }
            return g_sortAscending ? c < 0 : c > 0;
        });
    }

    void PopulateList()
    {
        HWND list = Ctl(IDC_LIST);
        const int filter = static_cast<int>(SendMessageW(Ctl(IDC_FILTER), CB_GETCURSEL, 0, 0));
        g_visible.clear();
        for (int i = 0; i < static_cast<int>(g_preview.rows.size()); ++i) {
            const auto& r = g_preview.rows[i];
            const bool show = filter == 0 || (filter == 1 && r.status == builder::Status::Compiles) ||
                              (filter == 2 && r.status != builder::Status::Compiles) || (filter == 3 && r.isProtected);
            if (show)
                g_visible.push_back(i);
        }
        SortVisible();

        g_populating = true;
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(list);
        for (int v = 0; v < static_cast<int>(g_visible.size()); ++v) {
            const auto& r = g_preview.rows[g_visible[v]];
            std::wstring t0 = CellText(r, 0);
            LVITEMW it{};
            it.mask = LVIF_TEXT | LVIF_PARAM;
            it.iItem = v;
            it.pszText = &t0[0];
            it.lParam = g_visible[v];
            ListView_InsertItem(list, &it);
            for (int c = 1; c < 7; ++c) {
                std::wstring t = CellText(r, c);
                ListView_SetItemText(list, v, c, &t[0]);
            }
            ListView_SetCheckState(list, v, r.isProtected);
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, nullptr, TRUE);
        g_populating = false;
    }

    void UpdateSetupStatus()
    {
        const auto& p = g_preview;
        if (!p.ok) {
            SetText(IDC_SETUPSTATUS, L"Setup: scan to see the current state.");
            return;
        }
        const SetupState& st = p.setup.state;
        std::wstring t = L"Setup: ";
        if (st.completed)
            t += L"completed by " + W(st.method) + L" on " + W(st.timestamp) + L" (setup version " +
                 std::to_wstring(st.version) + L")  \x2022  ";
        t += W(SetupNeedText(p.setup.need));
        if (!p.setup.detail.empty())
            t += L" (" + W(p.setup.detail) + L")";
        if (p.setup.need == SetupNeed::None)
            t += L"  \x2022  the game will do nothing at launch.";
        else if (p.setup.need == SetupNeed::Suspended)
            t += L"  \x2022  the game will not set up by itself until you Apply.";
        else
            t += L"  \x2022  Apply now, or the game will do it at the next launch.";
        SetText(IDC_SETUPSTATUS, t);
    }

    void UpdateSummary()
    {
        const auto& p = g_preview;
        UpdateSetupStatus();
        if (!p.ok) {
            SetText(IDC_SUMMARY, L"Choose your setup, then Scan load order.");
            return;
        }
        const std::size_t fullAfter = p.fullPlugins - p.compiledFull + p.dummiesUsed;
        wchar_t room[64];
        if (p.archiveBudget == static_cast<std::size_t>(-1))
            swprintf(room, std::size(room), L"full list supplied in game");
        else
            swprintf(room, std::size(room), L"%zu characters", p.archiveBudget);
        wchar_t buf[512];
        swprintf(buf, std::size(buf),
            L"%zu active plugins (%zu full, %zu light)   \x2022   %zu compile into %zu dummy plugin(s)   \x2022   "
            L"full slots: %zu \x2192 %zu of 254   \x2022   archive list: %ls",
            p.activePlugins, p.fullPlugins, p.lightPlugins, p.compiled, p.dummiesUsed, p.fullPlugins, fullAfter, room);
        SetText(IDC_SUMMARY, buf);
    }

    // ------------------------------------------------------------------
    // Actions
    // ------------------------------------------------------------------
    void SetBusy(bool busy)
    {
        for (int id : { IDC_SCAN, IDC_APPLY, IDC_RESTORE, IDC_KIND_MO2, IDC_KIND_STD })
            EnableWindow(Ctl(id), !busy);
        HWND bar = Ctl(IDC_PROGRESS);
        ShowWindow(bar, busy ? SW_SHOW : SW_HIDE);
        SendMessageW(bar, PBM_SETMARQUEE, busy, 0);
        SetText(IDC_SCAN, busy ? L"Scanning\x2026" : L"Scan load order");
        if (!busy)
            UpdateKindControls();
    }

    void SaveSettings()
    {
        SaveSetting(L"Kind", IsMo2() ? L"MO2" : L"Standalone");
        SaveSetting(L"Instance", CurrentInstance().wstring());
        SaveSetting(L"Profile", GetText(IDC_MO2_PROFILE));
        SaveSetting(L"Game", GetText(IDC_GAME));
        SaveSetting(L"Output", GetText(IDC_OUTPUT));
    }

    void StartScan()
    {
        if (g_scanning.exchange(true))
            return;
        SaveSettings();
        SetBusy(true);
        AppendLog(L"Scanning " + std::wstring(IsMo2() ? L"Mod Organizer 2 profile " + GetText(IDC_MO2_PROFILE) : L"standalone install") + L"\x2026");
        builder::Config cfg = CurrentConfig();
        std::thread([cfg]() {
            auto* result = new builder::Preview(builder::RunPreview(cfg));
            PostMessageW(g_wnd, WM_APP_SCANDONE, 0, reinterpret_cast<LPARAM>(result));
        }).detach();
    }

    bool ProcessRunning(const wchar_t* exe)
    {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE)
            return false;
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        bool found = false;
        for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe))
            found = _wcsicmp(pe.szExeFile, exe) == 0;
        CloseHandle(snap);
        return found;
    }

    bool ReadyToChangeFiles()
    {
        if (ProcessRunning(L"Fallout4.exe")) {
            MessageBoxW(g_wnd, L"Fallout 4 is running. Close the game first.", L"CSV Builder", MB_ICONWARNING);
            return false;
        }
        if (IsMo2() && ProcessRunning(L"ModOrganizer.exe")) {
            const int r = MessageBoxW(g_wnd,
                L"Mod Organizer 2 is running. It can write its own plugin list back over plugins.txt.\n\n"
                L"Close MO2 first (recommended), or continue anyway - the plugin will notice a reverted "
                L"plugins.txt at the next launch and set it up again.\n\nContinue now?",
                L"CSV Builder", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2);
            if (r != IDYES)
                return false;
        }
        return true;
    }

    void StartApply()
    {
        if (g_scanning || !ReadyToChangeFiles())
            return;
        const std::wstring msg =
            L"Apply the setup now? This will:\n\n"
            L"  \x2022 compile the plugins marked \"Compiled by setup\" into the Dummy plugins\n"
            L"  \x2022 write the CSV data (loadorder_mapped_filtered_clean.csv, slot.cfg)\n"
            L"  \x2022 update plugins.txt and loadorder.txt (compiled plugins off, dummies on)\n"
            L"  \x2022 add their archives to sResourceArchiveList2 in Fallout4Custom.ini\n"
            L"  \x2022 mark the setup as completed, so the game does nothing at launch\n\n"
            L"Backups are kept, and \"Restore original\" undoes everything.\n"
            L"Compiled records get new FormIDs: start a new game after the first setup.";
        if (MessageBoxW(g_wnd, msg.c_str(), L"CSV Builder - Apply setup", MB_ICONQUESTION | MB_OKCANCEL) != IDOK)
            return;
        if (g_preview.ok && !g_preview.wouldLeave.empty()) {
            std::wstring warn = L"These plugins are compiled now but would be switched back on by this setup:\n\n";
            for (std::size_t i = 0; i < g_preview.wouldLeave.size() && i < 15; ++i)
                warn += L"  \x2022 " + W(g_preview.wouldLeave[i]) + L"\n";
            if (g_preview.wouldLeave.size() > 15)
                warn += L"  \x2026 and " + std::to_wstring(g_preview.wouldLeave.size() - 15) + L" more\n";
            warn += L"\nTheir records get their original FormIDs back: items from them in saves made with the current "
                    L"setup will be lost. Continue only if you start a new game, or fix the cause first "
                    L"(for example protect or remove the plugin that changed).\n\nContinue?";
            if (MessageBoxW(g_wnd, warn.c_str(), L"CSV Builder - saves at risk", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
                return;
        }
        g_scanning = true;
        SaveSettings();
        SetBusy(true);
        SetText(IDC_APPLY, L"Applying\x2026");
        AppendLog(L"Applying setup\x2026");
        builder::Config cfg = CurrentConfig();
        std::thread([cfg]() {
            auto* result = new builder::ApplyResult(builder::ApplySetup(cfg));
            PostMessageW(g_wnd, WM_APP_APPLYDONE, 0, reinterpret_cast<LPARAM>(result));
        }).detach();
    }

    void RestoreOriginal()
    {
        if (g_scanning || !ReadyToChangeFiles())
            return;
        if (MessageBoxW(g_wnd,
                L"Restore the original setup?\n\nCompiled plugins are switched on again, the Dummy plugins are "
                L"restored and switched off, and the archive list is put back.\n\nThe game will not set up "
                L"by itself again until you use Apply setup.",
                L"CSV Builder - Restore original", MB_ICONQUESTION | MB_OKCANCEL) != IDOK)
            return;
        const std::string err = builder::RestoreOriginal(CurrentConfig());
        if (!err.empty()) {
            MessageBoxW(g_wnd, W(err).c_str(), L"CSV Builder", MB_ICONERROR);
            return;
        }
        AppendLog(L"Original setup restored.");
        StartScan();
    }

    void OnProtectToggled(int item, bool checked)
    {
        LVITEMW it{};
        it.mask = LVIF_PARAM;
        it.iItem = item;
        if (!ListView_GetItem(Ctl(IDC_LIST), &it))
            return;
        auto& row = g_preview.rows[static_cast<std::size_t>(it.lParam)];
        if (row.isProtected == checked)
            return;
        const std::string err = builder::SetProtected(g_preview, row.plugin, checked);
        if (!err.empty()) {
            MessageBoxW(g_wnd, W(err).c_str(), L"CSV Builder", MB_ICONERROR);
            return;
        }
        row.isProtected = checked;
        AppendLog(W(row.plugin) + (checked ? L" protected" : L" no longer protected") + L" (protected_plugins.json). Scan again to see the effect.");
        std::wstring t = checked ? L"Protected (scan again to update)" : L"Unprotected (scan again to update)";
        ListView_SetItemText(Ctl(IDC_LIST), item, 6, &t[0]);
    }

    // ------------------------------------------------------------------
    // Layout
    // ------------------------------------------------------------------
    void Layout()
    {
        RECT rc;
        GetClientRect(g_wnd, &rc);
        const int W_ = rc.right, H = rc.bottom, m = S(12), rowH = S(24), lab = S(110);
        auto place = [](int id, int x, int y, int w, int h) { MoveWindow(Ctl(id), x, y, w, h, TRUE); };

        int y = m;
        const int groupH = S(4 * 30 + 28);
        place(IDC_SETUP_GROUP, m, y, W_ - 2 * m, groupH);
        int gy = y + S(22);
        const int gx = m + S(12), gw = W_ - 2 * m - S(24);
        place(IDC_KIND_MO2, gx, gy, S(150), rowH);
        place(IDC_KIND_STD, gx + S(160), gy, S(220), rowH);
        gy += S(30);
        const int btn = S(84);
        place(IDC_MO2_LABEL, gx, gy + S(4), lab, rowH);
        place(IDC_MO2_INSTANCE, gx + lab, gy, gw - lab - btn - S(6) - S(230), S(300));
        place(IDC_MO2_BROWSE, gx + gw - btn - S(230), gy, btn, rowH);
        place(IDC_PROFILE_LABEL, gx + gw - S(140), gy + S(4), S(50), rowH);
        place(IDC_MO2_PROFILE, gx + gw - S(140) + S(52), gy, S(140) - S(52), S(300));
        gy += S(30);
        place(IDC_GAME_LABEL, gx, gy + S(4), lab, rowH);
        place(IDC_GAME, gx + lab, gy, gw - lab - 2 * btn - S(12), rowH);
        place(IDC_GAME_BROWSE, gx + gw - 2 * btn - S(6), gy, btn, rowH);
        place(IDC_GAME_DETECT, gx + gw - btn, gy, btn, rowH);
        gy += S(30);
        place(IDC_OUT_LABEL, gx, gy + S(4), lab, rowH);
        place(IDC_OUTPUT, gx + lab, gy, gw - lab - 2 * btn - S(12), rowH);
        place(IDC_OUTPUT_BROWSE, gx + gw - 2 * btn - S(6), gy, btn, rowH);
        place(IDC_OUTPUT_OPEN, gx + gw - btn, gy, btn, rowH);
        y += groupH + S(10);

        place(IDC_SCAN, m, y, S(140), S(30));
        place(IDC_APPLY, m + S(148), y, S(140), S(30));
        place(IDC_RESTORE, m + S(296), y, S(140), S(30));
        place(IDC_FILTER, W_ - m - S(190), y + S(2), S(190), S(200));
        y += S(38);
        place(IDC_SETUPSTATUS, m, y, W_ - 2 * m, rowH);
        y += S(24);
        place(IDC_SUMMARY, m, y, W_ - 2 * m - S(170), rowH);
        place(IDC_PROGRESS, W_ - m - S(160), y + S(4), S(160), S(14));
        y += S(28);

        const int logH = S(130);
        place(IDC_LIST, m, y, W_ - 2 * m, H - y - logH - m - S(8));
        place(IDC_LOG, m, H - logH - m, W_ - 2 * m, logH);
    }

    HWND Make(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex = 0)
    {
        HWND h = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g_wnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        return h;
    }

    void CreateControls()
    {
        Make(L"BUTTON", L"Setup", BS_GROUPBOX, IDC_SETUP_GROUP);
        Make(L"BUTTON", L"Mod Organizer 2", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, IDC_KIND_MO2);
        Make(L"BUTTON", L"Standalone / Vortex / manual", BS_AUTORADIOBUTTON, IDC_KIND_STD);
        Make(L"STATIC", L"MO2 instance:", 0, IDC_MO2_LABEL);
        Make(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP, IDC_MO2_INSTANCE);
        Make(L"BUTTON", L"Browse\x2026", WS_TABSTOP, IDC_MO2_BROWSE);
        Make(L"STATIC", L"Profile:", 0, IDC_PROFILE_LABEL);
        Make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_MO2_PROFILE);
        Make(L"STATIC", L"Fallout 4 folder:", 0, IDC_GAME_LABEL);
        Make(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, IDC_GAME, WS_EX_CLIENTEDGE);
        Make(L"BUTTON", L"Browse\x2026", WS_TABSTOP, IDC_GAME_BROWSE);
        Make(L"BUTTON", L"Detect", WS_TABSTOP, IDC_GAME_DETECT);
        Make(L"STATIC", L"Output folder:", 0, IDC_OUT_LABEL);
        Make(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, IDC_OUTPUT, WS_EX_CLIENTEDGE);
        Make(L"BUTTON", L"Browse\x2026", WS_TABSTOP, IDC_OUTPUT_BROWSE);
        Make(L"BUTTON", L"Open", WS_TABSTOP, IDC_OUTPUT_OPEN);

        Make(L"BUTTON", L"Scan load order", BS_DEFPUSHBUTTON | WS_TABSTOP, IDC_SCAN);
        Make(L"BUTTON", L"Apply setup", WS_TABSTOP, IDC_APPLY);
        Make(L"BUTTON", L"Restore original", WS_TABSTOP, IDC_RESTORE);
        HWND filter = Make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, IDC_FILTER);
        for (const wchar_t* f : { L"Show: all plugins", L"Show: compiled by setup", L"Show: staying in load order", L"Show: protected" })
            SendMessageW(filter, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f));
        SendMessageW(filter, CB_SETCURSEL, 0, 0);

        Make(L"STATIC", L"", SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS, IDC_SETUPSTATUS);
        HWND summary = Make(L"STATIC", L"", SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS, IDC_SUMMARY);
        SendMessageW(summary, WM_SETFONT, reinterpret_cast<WPARAM>(g_bold), TRUE);
        HWND bar = Make(PROGRESS_CLASSW, L"", PBS_MARQUEE, IDC_PROGRESS);
        ShowWindow(bar, SW_HIDE);

        HWND list = Make(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SHOWSELALWAYS | WS_TABSTOP, IDC_LIST, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_CHECKBOXES | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        struct Col { const wchar_t* name; int width; int fmt; };
        const Col cols[] = { { L"Protect / #", 86, LVCFMT_LEFT }, { L"Plugin", 250, LVCFMT_LEFT }, { L"Category", 90, LVCFMT_LEFT },
                             { L"New", 56, LVCFMT_RIGHT }, { L"Overrides", 72, LVCFMT_RIGHT }, { L"Dummy plugin", 170, LVCFMT_LEFT },
                             { L"Result", 420, LVCFMT_LEFT } };
        for (int i = 0; i < 7; ++i) {
            LVCOLUMNW c{};
            c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
            c.pszText = const_cast<wchar_t*>(cols[i].name);
            c.cx = S(cols[i].width);
            c.fmt = cols[i].fmt;
            ListView_InsertColumn(list, i, &c);
        }

        Make(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, IDC_LOG, WS_EX_CLIENTEDGE);

        // Tooltips for the less obvious controls.
        HWND tip = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP, 0, 0, 0, 0, g_wnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(tip, TTM_SETMAXTIPWIDTH, 0, S(420));
        auto addTip = [&](int id, const wchar_t* text) {
            TOOLINFOW ti{};
            ti.cbSize = sizeof(ti);
            ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            ti.hwnd = g_wnd;
            ti.uId = reinterpret_cast<UINT_PTR>(Ctl(id));
            ti.lpszText = const_cast<wchar_t*>(text);
            SendMessageW(tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
        };
        addTip(IDC_OUTPUT, L"Where the CSV, slot.cfg and protected_plugins.json are written. With MO2 the default is the "
                           L"overwrite folder, which every profile's game sees.");
        addTip(IDC_APPLY, L"Preferred: set everything up now (CSV data, compiled dummy plugins, plugins.txt, "
                          L"loadorder.txt, archive list) and mark setup as completed. The game then does nothing at launch. "
                          L"Without this the plugin sets itself up at the first launch.");
        addTip(IDC_RESTORE, L"Undo the setup: compiled plugins on again, dummy plugins and archive list restored.");
        addTip(IDC_LIST, L"Tick a plugin to protect it: it is never compiled or routed.");
    }

    void InitialState()
    {
        g_instances = mo2::FindInstances(KnownFolder(FOLDERID_LocalAppData));
        HWND inst = Ctl(IDC_MO2_INSTANCE);
        for (const auto& i : g_instances)
            SendMessageW(inst, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(W(i.name).c_str()));

        const std::wstring kind = LoadSetting(L"Kind");
        const std::wstring savedInstance = LoadSetting(L"Instance");
        const bool mo2 = kind == L"MO2" || (kind.empty() && !g_instances.empty());
        SendMessageW(Ctl(mo2 ? IDC_KIND_MO2 : IDC_KIND_STD), BM_SETCHECK, BST_CHECKED, 0);

        int pick = g_instances.empty() ? -1 : 0;
        for (std::size_t i = 0; i < g_instances.size(); ++i)
            if (g_instances[i].dir.wstring() == savedInstance)
                pick = static_cast<int>(i);
        if (pick >= 0)
            SendMessageW(inst, CB_SETCURSEL, pick, 0);
        else if (!savedInstance.empty())
            SetText(IDC_MO2_INSTANCE, savedInstance);

        SetText(IDC_OUTPUT, LoadSetting(L"Output"));
        std::wstring game = LoadSetting(L"Game");
        if (game.empty())
            game = DetectGame().wstring();
        SetText(IDC_GAME, game);
        if (mo2)
            LoadProfiles(LoadSetting(L"Profile"));
        UpdateKindControls();
        UpdateSummary();

        AppendLog(L"aSWMultiplexer CSV Builder. The game routes and compiles automatically at every launch; "
                  L"this tool shows what it will do and lets you protect plugins or pin the routing.");
        if (g_instances.empty())
            AppendLog(L"No global Mod Organizer 2 instance found - use Browse\x2026 for a portable instance, or Standalone.");
    }

    // ------------------------------------------------------------------
    // Window procedure
    // ------------------------------------------------------------------
    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        switch (msg) {
        case WM_CREATE:
            g_wnd = hwnd;
            CreateControls();
            InitialState();
            return 0;

        case WM_SIZE:
            Layout();
            return 0;

        case WM_GETMINMAXINFO: {
            auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
            mm->ptMinTrackSize = { S(860), S(560) };
            return 0;
        }

        case WM_COMMAND: {
            const int id = LOWORD(wp), code = HIWORD(wp);
            switch (id) {
            case IDC_KIND_MO2:
            case IDC_KIND_STD:
                if (code == BN_CLICKED) {
                    UpdateKindControls();
                    if (IsMo2())
                        LoadProfiles(L"");
                }
                break;
            case IDC_MO2_INSTANCE:
                if (code == CBN_SELCHANGE) {
                    // The edit text updates after the notification.
                    const int sel = static_cast<int>(SendMessageW(Ctl(IDC_MO2_INSTANCE), CB_GETCURSEL, 0, 0));
                    if (sel >= 0 && sel < static_cast<int>(g_instances.size()))
                        SetText(IDC_MO2_INSTANCE, W(g_instances[sel].name));
                    LoadProfiles(L"");
                }
                else if (code == CBN_KILLFOCUS) {
                    LoadProfiles(GetText(IDC_MO2_PROFILE));
                }
                break;
            case IDC_MO2_PROFILE:
                if (code == CBN_SELCHANGE)
                    UpdateOutputCue();
                break;
            case IDC_MO2_BROWSE:
                if (fs::path p = PickFolder(L"Choose the folder that contains ModOrganizer.ini"); !p.empty()) {
                    SetText(IDC_MO2_INSTANCE, p.wstring());
                    LoadProfiles(L"");
                }
                break;
            case IDC_GAME_BROWSE:
                if (fs::path p = PickFolder(L"Choose the Fallout 4 folder (contains Fallout4.exe)"); !p.empty()) {
                    SetText(IDC_GAME, p.wstring());
                    UpdateOutputCue();
                }
                break;
            case IDC_GAME_DETECT:
                if (fs::path p = DetectGame(); !p.empty()) {
                    SetText(IDC_GAME, p.wstring());
                    AppendLog(L"Fallout 4 found: " + p.wstring());
                }
                else {
                    AppendLog(L"Fallout 4 was not found in the registry or Steam libraries - use Browse\x2026.");
                }
                UpdateOutputCue();
                break;
            case IDC_GAME:
                if (code == EN_KILLFOCUS)
                    UpdateOutputCue();
                break;
            case IDC_OUTPUT_BROWSE:
                if (fs::path p = PickFolder(L"Choose the output folder"); !p.empty())
                    SetText(IDC_OUTPUT, p.wstring());
                break;
            case IDC_OUTPUT_OPEN: {
                fs::path p = fs::path(GetText(IDC_OUTPUT));
                if (p.empty())
                    p = builder::DefaultOutputDir(CurrentConfig());
                std::error_code ec;
                fs::create_directories(p, ec);
                ShellExecuteW(hwnd, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                break;
            }
            case IDC_SCAN:
                StartScan();
                break;
            case IDC_APPLY:
                StartApply();
                break;
            case IDC_RESTORE:
                RestoreOriginal();
                break;
            case IDC_FILTER:
                if (code == CBN_SELCHANGE)
                    PopulateList();
                break;
            }
            return 0;
        }

        case WM_NOTIFY: {
            auto* hdr = reinterpret_cast<NMHDR*>(lp);
            if (hdr->idFrom != IDC_LIST)
                break;
            if (hdr->code == LVN_ITEMCHANGED && !g_populating) {
                auto* nm = reinterpret_cast<NMLISTVIEW*>(lp);
                if ((nm->uChanged & LVIF_STATE) && ((nm->uNewState ^ nm->uOldState) & LVIS_STATEIMAGEMASK) &&
                    (nm->uOldState & LVIS_STATEIMAGEMASK))
                    OnProtectToggled(nm->iItem, ListView_GetCheckState(hdr->hwndFrom, nm->iItem) != 0);
            }
            else if (hdr->code == LVN_COLUMNCLICK) {
                auto* nm = reinterpret_cast<NMLISTVIEW*>(lp);
                g_sortAscending = nm->iSubItem == g_sortColumn ? !g_sortAscending : true;
                g_sortColumn = nm->iSubItem;
                PopulateList();
            }
            else if (hdr->code == NM_CUSTOMDRAW) {
                auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(lp);
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT)
                    return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                    const auto idx = static_cast<std::size_t>(cd->nmcd.lItemlParam);
                    if (idx < g_preview.rows.size()) {
                        switch (g_preview.rows[idx].status) {
                        case builder::Status::Compiles: cd->clrText = RGB(0, 120, 60); break;
                        case builder::Status::Stays:    cd->clrText = RGB(176, 96, 0); break;
                        default:                        cd->clrText = RGB(110, 110, 110); break;
                        }
                    }
                    return CDRF_DODEFAULT;
                }
            }
            break;
        }

        case WM_APP_LOG: {
            std::unique_ptr<std::wstring> line(reinterpret_cast<std::wstring*>(lp));
            AppendLog(*line);
            return 0;
        }

        case WM_APP_SCANDONE: {
            std::unique_ptr<builder::Preview> p(reinterpret_cast<builder::Preview*>(lp));
            g_scanning = false;
            SetBusy(false);
            if (!p->ok) {
                AppendLog(L"Scan failed: " + W(p->error));
                MessageBoxW(hwnd, W(p->error).c_str(), L"CSV Builder - scan failed", MB_ICONWARNING);
                return 0;
            }
            g_preview = std::move(*p);
            PopulateList();
            UpdateSummary();
            AppendLog(L"Scan complete. Output folder: " + g_preview.outputDir.wstring());
            return 0;
        }

        case WM_APP_APPLYDONE: {
            std::unique_ptr<builder::ApplyResult> r(reinterpret_cast<builder::ApplyResult*>(lp));
            g_scanning = false;
            SetBusy(false);
            SetText(IDC_APPLY, L"Apply setup");
            if (!r->ok) {
                AppendLog(L"Apply failed: " + W(r->error));
                MessageBoxW(hwnd, W(r->error).c_str(), L"CSV Builder - Apply failed", MB_ICONERROR);
            }
            else {
                const auto& c = r->outcome.compile;
                wchar_t buf[512];
                swprintf(buf, std::size(buf),
                    L"Setup complete.\n\n%zu plugins compiled into %zu dummy plugin(s), %zu archive(s) added to the archive list.\n\n"
                    L"The game will find a completed setup and do nothing at launch.",
                    c.compiledPlugins.size(), c.outputs.size(), c.archives.size());
                AppendLog(buf);
                MessageBoxW(hwnd, buf, L"CSV Builder", MB_ICONINFORMATION);
            }
            StartScan();
            return 0;
        }

        case WM_CLOSE:
            if (!g_scanning)
                SaveSettings();
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            SetLogSink(nullptr);
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int show)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);

    HDC screen = GetDC(nullptr);
    g_dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(nullptr, screen);

    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW bold = ncm.lfMessageFont;
    bold.lfWeight = FW_SEMIBOLD;
    g_bold = CreateFontIndirectW(&bold);

    // The engine logs next to the tool, never into the game's Multiplexer.log.
    SetLogFileOverride((ExeDir() / "csvbuilder_gui.log").string());
    clear_log();
    SetLogSink(&LogSink);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"aSWMultiplexerCSVBuilder";
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    if (!wc.hIcon)
        wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"aSWMultiplexer \x2013 CSV Builder", WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, S(1180), S(760), nullptr, nullptr, instance, nullptr);
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        if (!IsDialogMessageW(hwnd, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    CoUninitialize();
    return 0;
}
