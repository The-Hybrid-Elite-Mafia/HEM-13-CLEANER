// =============================================================================
//  HEM plug-in rack window (see PluginRackWindow.hpp)
// =============================================================================
#ifdef _WIN32
#include "rack/PluginRackWindow.hpp"

#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cwctype>
#include <memory>

namespace hem::rack {
namespace {

constexpr wchar_t kClass[] = L"HemPluginRackWindow";
constexpr int kSearchId = 1000, kListId = 1001, kRescanId = 1200, kSlotBase = 1100;
constexpr int kClientW = 780, kClientH = 540;
constexpr COLORREF kBg = RGB(0x0B, 0x0D, 0x10), kPanel = RGB(0x16, 0x1A, 0x20);
constexpr COLORREF kText = RGB(0xE6, 0xEE, 0xF2), kCyan = RGB(0x00, 0xF0, 0xFF), kAmber = RGB(0xFF, 0x8C, 0x00);

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

} // namespace

bool runProbeFromCommandLine(int& exitCode) {
    int argc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!wargv) return false;
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) args.push_back(narrow(wargv[i]));
    LocalFree(wargv);
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    return hem::vst::runProbeIfRequested(argc, argv.data(), exitCode);
}

std::filesystem::path appDataFile(const wchar_t* appFolder, const wchar_t* file) {
    PWSTR roaming = nullptr;
    std::filesystem::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming)) && roaming)
        dir = std::filesystem::path(roaming) / L"HybridEliteMafia" / appFolder;
    else
        dir = std::filesystem::temp_directory_path() / L"HybridEliteMafia" / appFolder;
    if (roaming) CoTaskMemFree(roaming);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir / file;
}

PluginRackWindow::PluginRackWindow(hem::vst::InsertChain& chain, std::filesystem::path cacheFile, Callbacks cb)
    : chain_(chain), cacheFile_(std::move(cacheFile)), cb_(std::move(cb)) {}

PluginRackWindow::~PluginRackWindow() {
    if (hwnd_) DestroyWindow(hwnd_);
    if (job_.valid()) job_.wait();
    if (font_) DeleteObject(font_);
    if (bold_) DeleteObject(bold_);
    if (bg_) DeleteObject(bg_);
    if (panel_) DeleteObject(panel_);
}

void PluginRackWindow::startScan(bool rescan) {
    if (job_.valid()) return;
    hem::vst::ScanOptions o;
    o.cacheFile = cacheFile_;
    o.probeExecutable = hem::vst::currentExecutablePath();   // a plug-in that crashes while loading can't take the app down
    job_ = std::async(std::launch::async, [o, rescan] {
        return rescan ? hem::vst::rescanVst3(o) : hem::vst::scanVst3(o);
    });
    setStatus("Finding your VST3 plug-ins...");
}

void PluginRackWindow::tick() {
    if (job_.valid() && job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const hem::vst::ScanReport rep = job_.get();
        plugins_ = rep.plugins();
        std::stable_sort(plugins_.begin(), plugins_.end(), [](const auto& a, const auto& b) {
            return a.vendor != b.vendor ? a.vendor < b.vendor : a.name < b.name;
        });
        failedFiles_ = static_cast<int>(rep.failures().size());
        refillList();
        std::string s = std::to_string(plugins_.size()) + " plug-ins found.";
        if (failedFiles_) s += " " + std::to_string(failedFiles_) + " plug-in file(s) would not load.";
        setStatus(s);
        if (cb_.status) cb_.status("[PLUG-INS] " + s);
    }
    if (!isLocked()) chain_.idle();
    refreshSlots(false);
}

void PluginRackWindow::show(HWND owner) {
    if (!hwnd_) create(owner);
    if (!hwnd_) return;
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd_);
    refreshSlots(true);
}

void PluginRackWindow::hide() {
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
}

bool PluginRackWindow::loadPlugin(int index, int slot, std::string& message) {
    if (index < 0 || index >= static_cast<int>(plugins_.size())) { message = "Pick a plug-in in the list first."; return false; }
    if (isLocked()) { message = "Busy rendering. Try again when it finishes."; return false; }
    if (slot < 0) {
        for (int k = 0; k < hem::vst::InsertChain::kSlotCount; ++k)
            if (!chain_.occupied(k)) { slot = k; break; }
        if (slot < 0) { message = "All 6 slots are full. Remove one first."; return false; }
    }
    const auto& d = plugins_[static_cast<std::size_t>(index)];
    std::string err;
    if (!chain_.load(slot, d.modulePath, d.classUid, err)) {
        message = "Could not load " + d.name + ": " + err;
        return false;
    }
    message = "Loaded " + d.name + " into slot " + std::to_string(slot + 1) + ".";
    return true;
}

std::string PluginRackWindow::summary() const {
    const int n = chain_.occupiedCount();
    return n == 0 ? std::string("no plug-ins") : std::to_string(n) + " plug-in(s)";
}

void PluginRackWindow::setStatus(const std::string& s) {
    if (statusText_) SetWindowTextW(statusText_, widen(s).c_str());
}

void PluginRackWindow::create(HWND owner) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    if (!bg_) bg_ = CreateSolidBrush(kBg);
    if (!panel_) panel_ = CreateSolidBrush(kPanel);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = &PluginRackWindow::proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = bg_;
    wc.lpszClassName = kClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
    RECT r{0, 0, kClientW, kClientH};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRect(&r, style, FALSE);
    hwnd_ = CreateWindowExW(0, kClass, L"HEM PLUG-IN RACK", style, CW_USEDEFAULT, CW_USEDEFAULT,
                            r.right - r.left, r.bottom - r.top, owner, nullptr, inst, this);
    if (!hwnd_) return;
    if (!font_) font_ = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                    CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    if (!bold_) bold_ = CreateFontW(-18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                    CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    auto mk = [&](const wchar_t* cls, const wchar_t* text, DWORD st, int x, int y, int w, int h, int id, HFONT f) {
        HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | st, x, y, w, h, hwnd_,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(f ? f : font_), TRUE);
        return c;
    };
    mk(L"STATIC", L"HYBRID ELITE MAFIA \u2014 PLUG-IN RACK", SS_LEFT, 14, 10, 560, 24, 0, bold_);
    mk(L"STATIC", L"Your VST3 plug-ins run here after the cleanup, on the master output: slot 1 first, then 2 ... 6.",
       SS_LEFT, 14, 36, 750, 20, 0, nullptr);
    mk(L"STATIC", L"Find:", SS_LEFT, 14, 68, 40, 22, 0, nullptr);
    search_ = mk(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER, 56, 66, 290, 24, kSearchId, nullptr);
    list_ = mk(L"LISTBOX", L"", LBS_NOTIFY | WS_VSCROLL | WS_BORDER | LBS_NOINTEGRALHEIGHT, 14, 98, 332, 382, kListId, nullptr);
    countText_ = mk(L"STATIC", L"", SS_LEFT, 14, 482, 332, 20, 0, nullptr);
    for (int s = 0; s < hem::vst::InsertChain::kSlotCount; ++s) {
        const int y = 66 + s * 68;
        slotText_[static_cast<std::size_t>(s)] = mk(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, 366, y, 400, 22, 0, nullptr);
        const wchar_t* labels[4] = {L"LOAD SELECTED", L"OPEN WINDOW", L"BYPASS", L"REMOVE"};
        const int xs[4] = {366, 486, 606, 690}, ws[4] = {114, 114, 78, 76};
        for (int k = 0; k < 4; ++k)
            slotBtn_[static_cast<std::size_t>(s)][static_cast<std::size_t>(k)] =
                mk(L"BUTTON", labels[k], BS_PUSHBUTTON, xs[k], y + 24, ws[k], 28, kSlotBase + s * 10 + k, nullptr);
    }
    mk(L"BUTTON", L"RESCAN", BS_PUSHBUTTON, 14, 506, 100, 28, kRescanId, nullptr);
    statusText_ = mk(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, 124, 511, 640, 22, 0, nullptr);
    refillList();
    if (job_.valid()) setStatus("Finding your VST3 plug-ins...");
    else setStatus(std::to_string(plugins_.size()) + " plug-ins found. Double-click one to put it in the first empty slot.");
    refreshSlots(true);
}

void PluginRackWindow::refillList() {
    if (!list_) return;
    wchar_t buf[256]{};
    if (search_) GetWindowTextW(search_, buf, 255);
    const std::wstring needle = lower(buf);
    SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list_, LB_RESETCONTENT, 0, 0);
    visible_.clear();
    for (std::size_t i = 0; i < plugins_.size(); ++i) {
        const auto& d = plugins_[i];
        std::wstring line = widen(d.name) + L"   (" + widen(d.vendor.empty() ? std::string("unknown maker") : d.vendor) + L")";
        if (d.isInstrument) line += L"  [instrument]";
        if (!needle.empty() && lower(line).find(needle) == std::wstring::npos) continue;
        SendMessageW(list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
        visible_.push_back(static_cast<int>(i));
    }
    SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list_, nullptr, TRUE);
    if (countText_) {
        std::wstring c = job_.valid() ? L"Scanning..." :
            std::to_wstring(visible_.size()) + L" of " + std::to_wstring(plugins_.size()) + L" plug-ins shown";
        SetWindowTextW(countText_, c.c_str());
    }
}

void PluginRackWindow::refreshSlots(bool force) {
    if (!hwnd_) return;
    for (int s = 0; s < hem::vst::InsertChain::kSlotCount; ++s) {
        const auto* p = chain_.plugin(s);
        std::string t = "SLOT " + std::to_string(s + 1) + ":  ";
        if (!p) t += "empty";
        else {
            t += p->name();
            if (chain_.bypassed(s)) t += "   [BYPASSED]";
        }
        if (!force && shown_[static_cast<std::size_t>(s)] == t) continue;
        shown_[static_cast<std::size_t>(s)] = t;
        SetWindowTextW(slotText_[static_cast<std::size_t>(s)], widen(t).c_str());
        const auto& b = slotBtn_[static_cast<std::size_t>(s)];
        SetWindowTextW(b[2], p && chain_.bypassed(s) ? L"UN-BYPASS" : L"BYPASS");
    }
}

void PluginRackWindow::onCommand(int id, int code) {
    if (id == kSearchId && code == EN_CHANGE) { refillList(); return; }
    if (id == kListId && code == LBN_DBLCLK) {
        const auto row = static_cast<int>(SendMessageW(list_, LB_GETCURSEL, 0, 0));
        std::string msg;
        if (row >= 0 && row < static_cast<int>(visible_.size())) loadPlugin(visible_[static_cast<std::size_t>(row)], -1, msg);
        setStatus(msg);
        if (cb_.status && !msg.empty()) cb_.status("[PLUG-INS] " + msg);
        refreshSlots(true);
        return;
    }
    if (id == kRescanId) {
        if (job_.valid()) { setStatus("Already looking for plug-ins..."); return; }
        plugins_.clear();
        refillList();
        startScan(true);
        return;
    }
    if (id >= kSlotBase && id < kSlotBase + 10 * hem::vst::InsertChain::kSlotCount) {
        const int slot = (id - kSlotBase) / 10, what = (id - kSlotBase) % 10;
        std::string msg;
        if (isLocked()) msg = "Busy rendering. Try again when it finishes.";
        else if (what == 0) {
            const auto row = static_cast<int>(SendMessageW(list_, LB_GETCURSEL, 0, 0));
            const int idx = row >= 0 && row < static_cast<int>(visible_.size()) ? visible_[static_cast<std::size_t>(row)] : -1;
            loadPlugin(idx, slot, msg);
        } else if (!chain_.plugin(slot)) {
            msg = "Slot " + std::to_string(slot + 1) + " is empty. Pick a plug-in in the list, then LOAD SELECTED.";
        } else if (auto* p = chain_.plugin(slot)) {
            if (what == 1) {
                std::string err;
                const bool open = p->toggleEditor(err);
                msg = !err.empty() ? p->name() + ": " + err : p->name() + (open ? " window opened." : " window closed.");
            } else if (what == 2) {
                chain_.setBypassed(slot, !chain_.bypassed(slot));
                msg = p->name() + (chain_.bypassed(slot) ? " bypassed." : " back on.");
            } else if (what == 3) {
                msg = "Removed " + p->name() + " from slot " + std::to_string(slot + 1) + ".";
                chain_.remove(slot);
            }
        }
        setStatus(msg);
        if (cb_.status && !msg.empty()) cb_.status("[PLUG-INS] " + msg);
        refreshSlots(true);
    }
}

LRESULT CALLBACK PluginRackWindow::proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE)
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* self = reinterpret_cast<PluginRackWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!self) return DefWindowProcW(h, m, w, l);
    if (!self->hwnd_) self->hwnd_ = h;
    return self->handle(m, w, l);
}

LRESULT PluginRackWindow::handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_COMMAND: onCommand(LOWORD(w), HIWORD(w)); return 0;
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(w);
        SetBkColor(dc, kBg);
        const HWND c = reinterpret_cast<HWND>(l);
        SetTextColor(dc, c == statusText_ ? kAmber : (GetDlgCtrlID(c) == 0 && c != countText_ ? kText : kCyan));
        for (const auto& t : slotText_) if (c == t) SetTextColor(dc, kCyan);
        return reinterpret_cast<LRESULT>(bg_);
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC dc = reinterpret_cast<HDC>(w);
        SetBkColor(dc, kPanel);
        SetTextColor(dc, kText);
        return reinterpret_cast<LRESULT>(panel_);
    }
    case WM_CLOSE: ShowWindow(hwnd_, SW_HIDE); return 0;
    case WM_DESTROY: hwnd_ = nullptr; return 0;
    default: break;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

} // namespace hem::rack
#endif
