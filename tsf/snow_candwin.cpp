#include "snow_candwin.h"

#include <windowsx.h>

#include <algorithm>

namespace snow {
namespace {

const wchar_t* kClassName = L"SnowWubiCandWnd";

COLORREF kBg = RGB(252, 252, 250);
COLORREF kBorder = RGB(160, 168, 178);
COLORREF kHeader = RGB(240, 242, 245);
COLORREF kText = RGB(28, 30, 34);
COLORREF kMuted = RGB(110, 118, 128);
COLORREF kHi = RGB(31, 95, 159);
COLORREF kHiText = RGB(255, 255, 255);
COLORREF kUser = RGB(158, 62, 20);
COLORREF kFixed = RGB(20, 110, 160);

HFONT MakeFont(int px, int weight = FW_NORMAL) {
    LOGFONTW lf{};
    lf.lfHeight = -px;
    lf.lfWeight = weight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Microsoft YaHei UI");
    return CreateFontIndirectW(&lf);
}

}  // namespace

void CandWindow::Create(HINSTANCE hinst) {
    if (hwnd_) return;
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClassName;
        RegisterClassExW(&wc);
        registered = true;
    }
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                            kClassName, L"雪翼候选", WS_POPUP,
                            0, 0, 10, 10, nullptr, nullptr, hinst, this);

    HDC screen = GetDC(nullptr);
    dpi_ = GetDeviceCaps(screen, LOGPIXELSY);
    ReleaseDC(nullptr, screen);
    fontH_ = MulDiv(16, dpi_, 96);
    rowH_ = fontH_ + MulDiv(13, dpi_, 96);
    headerH_ = fontH_ + MulDiv(11, dpi_, 96);
}

void CandWindow::Destroy() {
    if (hwnd_) {
        if (GetCapture() == hwnd_) ReleaseCapture();
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void CandWindow::Hide() {
    if (!hwnd_) return;
    if (GetCapture() == hwnd_) ReleaseCapture();
    mode_ = kModeCand;
    hot_ = -1;
    pressed_ = -1;
    ShowWindow(hwnd_, SW_HIDE);
}

void CandWindow::UpdateTracking() {
    if (tracking_) return;
    TRACKMOUSEEVENT tme{};
    tme.cbSize = sizeof(tme);
    tme.dwFlags = TME_LEAVE;
    tme.hwndTrack = hwnd_;
    if (TrackMouseEvent(&tme)) tracking_ = true;
}

// ------------------------------------------------------------------ 候选

void CandWindow::LayoutCand() {
    const int pad = MulDiv(10, dpi_, 96);
    HDC dc = GetDC(hwnd_);
    HFONT font = MakeFont(fontH_);
    HFONT small = MakeFont(MulDiv(12, dpi_, 96));
    HGDIOBJ old = SelectObject(dc, font);

    SIZE s{};
    int textW = 0;
    for (size_t i = 0; i < view_.items.size(); ++i) {
        std::wstring line = std::to_wstring(i + 1) + L". " + view_.items[i].text;
        if (view_.items[i].fixed) line += L" ※";
        GetTextExtentPoint32W(dc, line.c_str(), (int)line.size(), &s);
        if (!view_.items[i].tag.empty()) {
            SelectObject(dc, small);
            SIZE st{};
            GetTextExtentPoint32W(dc, view_.items[i].tag.c_str(),
                                  (int)view_.items[i].tag.size(), &st);
            s.cx += st.cx + MulDiv(18, dpi_, 96);
            SelectObject(dc, font);
        }
        textW = (std::max)(textW, (int)s.cx);
    }
    SelectObject(dc, small);
    std::wstring page = std::to_wstring(view_.pageIndex + 1) + L"/" +
                        std::to_wstring(view_.pageCount);
    SIZE sp{};
    GetTextExtentPoint32W(dc, page.c_str(), (int)page.size(), &sp);
    SIZE sc{};
    GetTextExtentPoint32W(dc, view_.code.c_str(), (int)view_.code.size(), &sc);
    SIZE sh{};
    if (!view_.hint.empty()) {
        GetTextExtentPoint32W(dc, view_.hint.c_str(), (int)view_.hint.size(), &sh);
    }

    SelectObject(dc, old);
    DeleteObject(font);
    DeleteObject(small);
    ReleaseDC(hwnd_, dc);

    const int minW = MulDiv(132, dpi_, 96);
    width_ = (std::max)((std::max)(textW + pad * 2, (int)sc.cx + (int)sp.cx + pad * 4), minW);
    if (sh.cx + pad * 2 > width_) width_ = sh.cx + pad * 2;

    const int lines = (std::max)(1, (int)view_.items.size());
    height_ = headerH_ + rowH_ * lines + pad;
    if (!view_.hint.empty()) height_ += rowH_ - MulDiv(4, dpi_, 96);
}

void CandWindow::ShowCandidates(const CandView& v, POINT caret) {
    if (!hwnd_) return;
    if (v.items.empty() && v.preedit.empty()) { Hide(); return; }

    if (mode_ == kModeMenu && GetCapture() == hwnd_) ReleaseCapture();
    mode_ = kModeCand;
    view_ = v;
    caret_ = caret;
    hot_ = -1;
    pressed_ = -1;
    LayoutCand();

    MONITORINFO mi{sizeof(mi)};
    HMONITOR mon = MonitorFromPoint(caret, MONITOR_DEFAULTTONEAREST);
    GetMonitorInfoW(mon, &mi);
    const int gap = MulDiv(4, dpi_, 96);
    int x = caret.x;
    int y = caret.y + gap;
    if (x + width_ > mi.rcWork.right) x = mi.rcWork.right - width_;
    if (y + height_ > mi.rcWork.bottom) y = caret.y - height_ - gap;
    if (x < mi.rcWork.left) x = mi.rcWork.left;
    if (y < mi.rcWork.top) y = mi.rcWork.top;

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width_, height_,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// ------------------------------------------------------------------ 菜单

void CandWindow::LayoutMenu() {
    const int pad = MulDiv(12, dpi_, 96);
    HDC dc = GetDC(hwnd_);
    HFONT font = MakeFont(fontH_);
    HGDIOBJ old = SelectObject(dc, font);
    int textW = MulDiv(120, dpi_, 96);
    for (const auto& m : menu_) {
        if (m.separator) continue;
        SIZE s{};
        GetTextExtentPoint32W(dc, m.text.c_str(), (int)m.text.size(), &s);
        textW = (std::max)(textW, (int)s.cx);
    }
    SelectObject(dc, old);
    DeleteObject(font);
    ReleaseDC(hwnd_, dc);

    width_ = textW + pad * 4;
    int h = MulDiv(8, dpi_, 96);
    for (const auto& m : menu_) {
        h += m.separator ? MulDiv(9, dpi_, 96) : rowH_;
    }
    height_ = h + MulDiv(8, dpi_, 96);
}

void CandWindow::ShowMenu(POINT pt, const std::vector<MenuItem>& items, size_t ctxIndex) {
    if (!hwnd_ || items.empty()) return;
    mode_ = kModeMenu;
    menu_ = items;
    ctx_ = ctxIndex;
    hot_ = -1;
    pressed_ = -1;
    LayoutMenu();

    MONITORINFO mi{sizeof(mi)};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    GetMonitorInfoW(mon, &mi);
    int x = pt.x;
    int y = pt.y;
    if (x + width_ > mi.rcWork.right) x = pt.x - width_;
    if (y + height_ > mi.rcWork.bottom) y = mi.rcWork.bottom - height_;
    if (x < mi.rcWork.left) x = mi.rcWork.left;
    if (y < mi.rcWork.top) y = mi.rcWork.top;

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width_, height_,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, FALSE);
    SetCapture(hwnd_);
}

bool CandWindow::InWindow(POINT screenPt) const {
    RECT rc{};
    if (!hwnd_ || !GetWindowRect(hwnd_, &rc)) return false;
    return PtInRect(&rc, screenPt) != 0;
}

// ------------------------------------------------------------------ 命中

int CandWindow::HitRow(POINT pt) const {
    if (mode_ != kModeMenu) {
        const int top = headerH_;
        if (pt.y < top) return -1;
        const int idx = (pt.y - top) / (rowH_ ? rowH_ : 1);
        if (idx < 0 || idx >= (int)view_.items.size()) return -1;
        return idx;
    }
    int y = MulDiv(4, dpi_, 96);
    for (size_t i = 0; i < menu_.size(); ++i) {
        const int h = menu_[i].separator ? MulDiv(9, dpi_, 96) : rowH_;
        if (pt.y >= y && pt.y < y + h) return menu_[i].separator ? -1 : (int)i;
        y += h;
    }
    return -1;
}

// ------------------------------------------------------------------ 绘制

void CandWindow::PaintCand(HDC hdc, const RECT& rc) {
    HBRUSH bg = CreateSolidBrush(kBg);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    const int pad = MulDiv(10, dpi_, 96);
    HFONT small = MakeFont(MulDiv(12, dpi_, 96));
    HGDIOBJ old = SelectObject(hdc, small);
    SetBkMode(hdc, TRANSPARENT);

    RECT hdr{pad, 0, rc.right - pad, headerH_};
    std::wstring pre = view_.preedit + view_.code;
    SetTextColor(hdc, kMuted);
    DrawTextW(hdc, pre.c_str(), -1, &hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    std::wstring page = std::to_wstring(view_.pageIndex + 1) + L"/" +
                        std::to_wstring(view_.pageCount);
    SetTextColor(hdc, view_.pageCount > 1 ? kHi : kMuted);
    DrawTextW(hdc, page.c_str(), -1, &hdr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    // 分隔线
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(226, 230, 235));
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    MoveToEx(hdc, 0, headerH_ - 1, nullptr);
    LineTo(hdc, rc.right, headerH_ - 1);
    SelectObject(hdc, oldPen);
    DeleteObject(pen);

    HFONT font = MakeFont(fontH_);
    SelectObject(hdc, font);

    for (size_t i = 0; i < view_.items.size(); ++i) {
        RECT r{0, headerH_ + rowH_ * (int)i, rc.right, headerH_ + rowH_ * (int)(i + 1)};
        const bool hi = (hot_ >= 0) ? (i == (size_t)hot_) : (i == 0);
        if (hi) {
            HBRUSH b = CreateSolidBrush(kHi);
            FillRect(hdc, &r, b);
            DeleteObject(b);
            SetTextColor(hdc, kHiText);
        } else if (view_.items[i].fixed) {
            SetTextColor(hdc, kFixed);
        } else if (view_.items[i].user) {
            SetTextColor(hdc, kUser);
        } else {
            SetTextColor(hdc, kText);
        }
        RECT tr = r;
        tr.left = pad;
        tr.right = rc.right - pad / 2;
        const std::wstring& tag = view_.items[i].tag;
        if (!tag.empty()) {
            SelectObject(hdc, small);
            SIZE st{};
            GetTextExtentPoint32W(hdc, tag.c_str(), (int)tag.size(), &st);
            SelectObject(hdc, font);
            tr.right -= st.cx + MulDiv(14, dpi_, 96);
        }
        std::wstring line = std::to_wstring(i + 1) + L". " + view_.items[i].text;
        if (view_.items[i].fixed) line += L" ※";
        DrawTextW(hdc, line.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (!tag.empty()) {
            RECT rr{r.left, r.top, rc.right - pad / 2, r.bottom};
            SelectObject(hdc, small);
            SetTextColor(hdc, hi ? kHiText : kMuted);
            DrawTextW(hdc, tag.c_str(), -1, &rr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(hdc, font);
        }
    }

    if (!view_.hint.empty()) {
        SelectObject(hdc, small);
        SetTextColor(hdc, kMuted);
        RECT hr{pad, rc.bottom - rowH_ + MulDiv(4, dpi_, 96), rc.right - pad, rc.bottom};
        DrawTextW(hdc, view_.hint.c_str(), -1, &hr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(hdc, old);
    DeleteObject(font);
    DeleteObject(small);
}

void CandWindow::PaintMenu(HDC hdc, const RECT& rc) {
    HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    const int pad = MulDiv(12, dpi_, 96);
    HFONT font = MakeFont(fontH_);
    HGDIOBJ old = SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);

    int y = MulDiv(4, dpi_, 96);
    for (size_t i = 0; i < menu_.size(); ++i) {
        const int h = menu_[i].separator ? MulDiv(9, dpi_, 96) : rowH_;
        RECT r{0, y, rc.right, y + h};
        if (menu_[i].separator) {
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(226, 230, 235));
            HGDIOBJ op = SelectObject(hdc, pen);
            MoveToEx(hdc, pad / 2, y + h / 2, nullptr);
            LineTo(hdc, rc.right - pad / 2, y + h / 2);
            SelectObject(hdc, op);
            DeleteObject(pen);
        } else {
            const bool hi = ((int)i == hot_);
            if (hi) {
                HBRUSH b = CreateSolidBrush(kHi);
                FillRect(hdc, &r, b);
                DeleteObject(b);
            }
            SetTextColor(hdc, !menu_[i].enabled ? RGB(178, 182, 188)
                                                : (hi ? kHiText : kText));
            RECT tr = r;
            tr.left = pad;
            tr.right = rc.right - pad;
            DrawTextW(hdc, menu_[i].text.c_str(), -1, &tr,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
        y += h;
    }

    SelectObject(hdc, old);
    DeleteObject(font);
}

LRESULT CALLBACK CandWindow::WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    CandWindow* self = reinterpret_cast<CandWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<CandWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(h, msg, wp, lp);

    POINT pt{};
    pt.x = GET_X_LPARAM(lp);
    pt.y = GET_Y_LPARAM(lp);

    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(h, &ps);
            RECT rc{};
            GetClientRect(h, &rc);
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
            HGDIOBJ ob = SelectObject(mem, bmp);
            if (self->mode_ == kModeMenu) self->PaintMenu(mem, rc);
            else self->PaintCand(mem, rc);
            RECT edge = rc;
            FrameRect(mem, &edge, (HBRUSH)GetStockObject(GRAY_BRUSH));
            BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, ob);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(h, &ps);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_MOUSEMOVE: {
            self->UpdateTracking();
            const int row = self->HitRow(pt);
            if (row != self->hot_) {
                self->hot_ = row;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            self->tracking_ = false;
            if (self->hot_ != -1) {
                self->hot_ = -1;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            RECT client{};
            GetClientRect(h, &client);
            if (!PtInRect(&client, pt)) {           // 菜单打开时点到窗口外
                self->Hide();
                return 0;
            }
            self->pressed_ = self->HitRow(pt);
            return 0;
        }

        case WM_LBUTTONUP: {
            const int row = self->HitRow(pt);
            if (self->mode_ == kModeMenu) {
                const int pressed = self->pressed_;
                self->pressed_ = -1;
                if (row >= 0 && row == pressed && row < (int)self->menu_.size() &&
                    self->menu_[row].enabled) {
                    const int cmd = self->menu_[row].cmd;
                    const size_t ctx = self->ctx_;
                    self->Hide();
                    if (self->onCommand) self->onCommand(cmd, ctx);
                }
                return 0;
            }
            const int pressed = self->pressed_;
            self->pressed_ = -1;
            if (row >= 0 && row == pressed && row < (int)self->view_.items.size()) {
                if (self->onPick) self->onPick((size_t)row);
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            if (self->mode_ == kModeMenu) { self->Hide(); return 0; }
            const int row = self->HitRow(pt);
            POINT sp = pt;
            ClientToScreen(h, &sp);
            if (row >= 0 && self->onContext) self->onContext((size_t)row, sp);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            if (self->mode_ == kModeCand && self->onPage) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                int steps = delta / WHEEL_DELTA;
                if (steps == 0) steps = delta > 0 ? 1 : -1;
                for (int i = 0; i < (steps < 0 ? -steps : steps); ++i) {
                    self->onPage(steps > 0 ? -1 : 1);
                }
            }
            return 0;
        }

        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (self->mode_ == kModeMenu && wp == VK_ESCAPE) { self->Hide(); return 0; }
            break;

        default:
            break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace snow
