// RamMeter: a tiny live RAM indicator for the Windows 11 taskbar, either as a normal
// tray icon or as a wider panel beside the tray.
// Plain Win32 + GDI, no C runtime, to keep its own memory use minimal.
#define UNICODE
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <shellapi.h>

enum { G_NONE, G_BARUNDER, G_BAR, G_VBAR, G_BLOCKS, G_RING, G_GAUGE, G_PIE,
       G_AREA, G_LINE, G_COLS, G_COUNT };
enum { T_NONE, T_PERCENT, T_LABEL, T_USED, T_USEDTOTAL, T_COUNT };
enum { ID_GRAPHIC = 100, ID_SIZE = 200, ID_COLOR = 300, ID_RATE = 400,
       ID_AUTOSTART = 500, ID_RESETPOS, ID_EXIT, ID_BOLD, ID_TEXT = 600, ID_LENGTH = 700,
       ID_PLACE = 800 };
enum { P_PANEL, P_TRAY };
#define WM_TRAY (WM_APP + 1)

static const WCHAR *const graphicNames[] = { L"None (text only)", L"Bar under text", L"Bar",
    L"Vertical bar", L"Blocks", L"Ring", L"Gauge", L"Pie", L"Area graph", L"Line graph",
    L"Column graph" };
static const WCHAR *const textNames[]  = { L"None", L"Percent", L"RAM + percent", L"Used GB",
    L"Used / total GB" };
static const WCHAR *const lengthNames[] = { L"Extra short", L"Short", L"Normal", L"Long" };
static const WCHAR *const placeNames[] = { L"Panel beside the tray", L"Tray icon" };
static const WCHAR *const sizeNames[]  = { L"Small", L"Medium", L"Large", L"Extra large" };
static const WCHAR *const colorNames[] = { L"By load (green / amber / red)",
    L"Windows accent", L"Monochrome" };
static const WCHAR *const rateNames[]  = { L"0.5 s", L"1 s", L"2 s", L"5 s" };
static const int capPx[]   = { 9, 11, 13, 17 };     // digit height
static const int graphPx[] = { 16, 20, 26, 34 };    // graphic height
static const int lenPx[]   = { 39, 48, 60, 75 };    // bar / graph length
static const int rateMs[] = { 500, 1000, 2000, 5000 };

#define RUNKEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define APP    L"RamMeter"
#define HIST   80
#define SS     4        // text supersampling
#define TRACK  60       // opacity of the unfilled part

static int graphic = G_RING, text = T_PERCENT, length = 2, place = P_TRAY, bold = 1, size = 1, color = 0, rate = 1, offset = 0;
static WCHAR exePath[MAX_PATH], iniPath[MAX_PATH];
static HINSTANCE inst;
static HWND wnd, host;     // taskbar panel; hidden window for tray messages and menus
static HICON icon;
static BOOL iconAdded;
static UINT msgTaskbarCreated;

static HDC dc, tdc;       // final picture, oversized text
static BYTE *tbits;
static int strideT, capH;
static HFONT font;
static DWORD *bits;
static int W, H, textW, textH, dpi, barH;   // current layout
static BOOL needLayout = TRUE, needDraw = TRUE;
static int posX = -1;

static BYTE hist[HIST];
static int histLen;
static int pct;
static DWORD usedTenths, totalGB;
static DWORD textCol, fillCol, accent;
static BOOL light;

static BOOL dragging, dragMoved;
static int dragStartX, dragStartOff;

static int px(int v) { return MulDiv(v, dpi, 96); }

// ---------- settings ----------
static void saveInt(const WCHAR *k, int v) {
    WCHAR b[16];
    wsprintfW(b, L"%d", v);
    WritePrivateProfileStringW(APP, k, b, iniPath);
}
static int loadInt(const WCHAR *k, int def, int count) {
    int v = (int)GetPrivateProfileIntW(APP, k, def, iniPath);
    return v >= 0 && v < count ? v : def;
}
static BOOL autostartOn(void) {
    return RegGetValueW(HKEY_CURRENT_USER, RUNKEY, APP, RRF_RT_REG_SZ, 0, 0, 0) == ERROR_SUCCESS;
}
static void setAutostart(BOOL on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUNKEY, 0, KEY_SET_VALUE, &k)) return;
    if (on) {
        WCHAR q[MAX_PATH + 3];
        int n = wsprintfW(q, L"\"%s\"", exePath);
        RegSetValueExW(k, APP, 0, REG_SZ, (BYTE *)q, (n + 1) * sizeof(WCHAR));
    } else {
        RegDeleteValueW(k, APP);
    }
    RegCloseKey(k);
}
static DWORD regDword(const WCHAR *key, const WCHAR *val, DWORD def) {
    DWORD v, n = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, key, val, RRF_RT_REG_DWORD, 0, &v, &n) ? def : v;
}

// ---------- drawing (premultiplied BGRA) ----------
static void blend(int x, int y, DWORD rgb, int a) {
    if (x < 0 || y < 0 || x >= W || y >= H || a <= 0) return;
    DWORD d = bits[y * W + x], out = 0;
    DWORD s = rgb | 0xFF000000;
    for (int sh = 0; sh < 32; sh += 8) {
        int sc = (s >> sh) & 255, dcn = (d >> sh) & 255;
        out |= (DWORD)((sc * a + dcn * (255 - a) + 127) / 255) << sh;
    }
    bits[y * W + x] = out;
}
static void fillRect(int x0, int y0, int x1, int y1, DWORD rgb, int a) {
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) blend(x, y, rgb, a);
}
// Vertical strip one pixel wide; y0/y1 are in 1/16 pixel for smooth edges.
static void vspan(int x, int y0, int y1, DWORD rgb, int a) {
    for (int y = y0 >> 4; y * 16 < y1; y++) {
        int t = y0 > y * 16 ? y0 : y * 16, b = y1 < y * 16 + 16 ? y1 : y * 16 + 16;
        blend(x, y, rgb, a * (b - t) / 16);
    }
}
// Smooth rounded rectangle. Only the part left of cr and below ct (1/8 pixel) is drawn.
static void rrect(int x0, int y0, int x1, int y1, int r, int cr, int ct, DWORD rgb, int a) {
    int L = (x0 + r) * 8, R = (x1 - r) * 8, T = (y0 + r) * 8, B = (y1 - r) * 8, r2 = r * r * 64;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            int n = 0;
            for (int s = 0; s < 16; s++) {
                int sx = x * 8 + 2 * (s & 3) + 1, sy = y * 8 + 2 * (s >> 2) + 1;
                if (sx > cr || sy < ct) continue;
                int dx = sx < L ? L - sx : sx > R ? sx - R : 0;
                int dy = sy < T ? T - sy : sy > B ? sy - B : 0;
                n += dx * dx + dy * dy <= r2;
            }
            blend(x, y, rgb, a * n / 16);
        }
}
static double angle(double y, double x) {
    double r;
    __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)");
    return r;
}
// Ring, pie (no hole) or 270 degree gauge, 4x4 supersampled.
static void dial(int x0, int y0, int diam, int thick, BOOL gauge) {
    double ro = diam / 2.0, ri = ro - thick, sweep = gauge ? 4.71238898 : 6.283185307;
    double lim = pct * sweep / 100;
    for (int y = 0; y < diam; y++)
        for (int x = 0; x < diam; x++) {
            int on = 0, off = 0;
            for (int s = 0; s < 16; s++) {
                double dx = x + ((s & 3) + .5) / 4 - ro, dy = y + ((s >> 2) + .5) / 4 - ro;
                double d2 = dx * dx + dy * dy;
                if (d2 > ro * ro || (ri > 0 && d2 < ri * ri)) continue;
                double t = angle(dx, -dy) - (gauge ? 3.92699082 : 0);   // clockwise from the start
                while (t < 0) t += 6.283185307;
                if (t < lim) on++; else if (t <= sweep) off++;
            }
            blend(x0 + x, y0 + y, textCol, off * TRACK / 16);
            blend(x0 + x, y0 + y, fillCol, on * 255 / 16);
        }
}
// Height of the history curve at column x of g, in 1/16 pixel; -1 where there is no data yet.
static int curve(int x, int g, int h) {
    int n = 20 * (length + 1), p = (n - 1) * 256 * x / (g - 1), i = histLen - n + (p >> 8), f = p & 255;
    if (i < 0) return -1;
    int a = hist[i], b = i + 1 < histLen ? hist[i + 1] : a;
    return (a * (256 - f) + b * f) * h / (256 * 100 / 16);
}

static int graphicH(void) { return place == P_TRAY ? H : px(graphPx[size]); }
static int graphicW(void) {
    if (place == P_TRAY) return graphic ? W : 0;
    switch (graphic) {
    case G_NONE:     return 0;
    case G_BARUNDER: return text ? 0 : px(lenPx[size]) * (length + 1) / 3;
    case G_VBAR:     return px(6 + 2 * size);
    case G_RING: case G_GAUGE: case G_PIE: return graphicH();
    case G_BLOCKS: {                                    // whole-pixel blocks, no leftover space
        int gaps = 9 * px(2), w = (px(lenPx[size]) * (length + 1) / 3 - gaps) / 10;
        return (w < 1 ? 1 : w) * 10 + gaps;
    }
    }
    return px(lenPx[size]) * (length + 1) / 3;
}

static void makeText(WCHAR *b, BOOL widest) {
    int u = widest ? totalGB * 10 : usedTenths;
    if (place == P_TRAY)          wsprintfW(b, L"%d", pct);
    else if (text == T_USED)           wsprintfW(b, L"%d.%d GB", u / 10, u % 10);
    else if (text == T_USEDTOTAL) wsprintfW(b, L"%d.%d / %d GB", u / 10, u % 10, totalGB);
    else wsprintfW(b, text == T_LABEL ? L"RAM %d%%" : L"%d%%", widest ? 100 : pct);
}

static HBITMAP makeDib(HDC d, int w, int h, int bpp, void **p) {
    struct { BITMAPINFOHEADER h; DWORD pal[256]; } bi;
    BITMAPINFOHEADER hd = { .biSize = sizeof hd, .biWidth = w, .biHeight = -h, .biPlanes = 1,
                            .biBitCount = bpp };
    bi.h = hd;
    for (int i = 0; i < 256; i++) bi.pal[i] = i * 0x010101;
    HBITMAP b = CreateDIBSection(d, (BITMAPINFO *)&bi, DIB_RGB_COLORS, p, 0, 0);
    HGDIOBJ old = SelectObject(d, b);
    if (GetObjectType(old) == OBJ_BITMAP) DeleteObject(old);
    return b;
}

static void layout(void) {
    WCHAR b[48];
    SIZE sz;
    if (!dc) { dc = CreateCompatibleDC(0); tdc = CreateCompatibleDC(0); }

    // Text is drawn at SS times its size and averaged down, which gives smooth, even strokes.
    // The font size is derived from a whole-pixel digit height (Segoe UI: 0.7 em) so that
    // the tops and bottoms of the digits land exactly on pixel edges.
    capH = px(capPx[size]);
    if (place == P_TRAY) {
        W = H = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
        capH = W * (pct == 100 ? 7 : 10) / 16;          // three digits need a smaller font
    }
    HFONT f = CreateFontW(-MulDiv(capH * SS, 10, 7), 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL,
                          0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
    SelectObject(tdc, f);
    if (font) DeleteObject(font);
    font = f;
    textW = 0;
    textH = capH + 2 + capH / 3 + 1;
    if (place == P_TRAY ? !graphic : text) {
        makeText(b, TRUE);
        GetTextExtentPoint32W(tdc, b, lstrlenW(b), &sz);
        textW = (sz.cx + SS - 1) / SS;
    }
    strideT = (textW * SS + 3) & ~3;
    makeDib(tdc, strideT ? strideT : 4, textH * SS, 8, (void **)&tbits);
    SetBkMode(tdc, TRANSPARENT);
    SetTextColor(tdc, 0xFFFFFF);
    SetTextAlign(tdc, TA_BASELINE);

    if (place == P_PANEL) {
        int g = graphicW();
        W = px(12) + g + textW + (g && textW ? px(6) : 0);
        H = barH;
    }
    makeDib(dc, W, H, 32, (void **)&bits);
    needLayout = FALSE;
    needDraw = TRUE;
    posX = -1;
}

static void drawText(int x0, int base, BOOL center) {
    WCHAR b[48];
    SIZE sz;
    for (int i = 0; i < strideT * textH * SS; i++) tbits[i] = 0;
    makeText(b, FALSE);
    int len = lstrlenW(b);
    GetTextExtentPoint32W(tdc, b, len, &sz);
    int off = center ? (textW - sz.cx / SS) / 2 * SS : 0;
    TextOutW(tdc, off, (capH + 2) * SS, b, len);
    GdiFlush();
    for (int y = 0; y < textH; y++)
        for (int x = 0; x < textW; x++) {
            int s = 0;
            for (int j = 0; j < SS; j++)
                for (int i = 0; i < SS; i++) s += tbits[(y * SS + j) * strideT + x * SS + i];
            blend(x0 + x, base - capH - 2 + y, textCol, s / (SS * SS));
        }
}

// Hand the finished picture to the notification area.
static void showIcon(void) {
    static BYTE mask[64 * 8];                           // all zero: alpha decides
    NOTIFYICONDATAW nd = { .cbSize = sizeof nd, .hWnd = host, .uID = 1,
                           .uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE, .uCallbackMessage = WM_TRAY };
    for (int i = 0; i < W * H; i++) {                   // icons want non-premultiplied colour
        DWORD c = bits[i], a = c >> 24, o = a << 24;
        if (a) for (int sh = 0; sh < 24; sh += 8) {
            DWORD v = (c >> sh & 255) * 255 / a;
            o |= (v > 255 ? 255 : v) << sh;
        }
        bits[i] = o;
    }
    nd.hIcon = CreateIcon(inst, W, H, 1, 32, mask, (BYTE *)bits);
    wsprintfW(nd.szTip, L"RAM %d%%  (%d.%d / %d GB)", pct, usedTenths / 10, usedTenths % 10, totalGB);
    if (!iconAdded || !Shell_NotifyIconW(NIM_MODIFY, &nd))
        iconAdded = Shell_NotifyIconW(NIM_ADD, &nd);    // retried on the next tick if it fails
    if (icon) DestroyIcon(icon);
    icon = nd.hIcon;
}
static void removeIcon(void) {
    NOTIFYICONDATAW nd = { .cbSize = sizeof nd, .hWnd = host, .uID = 1 };
    if (iconAdded) Shell_NotifyIconW(NIM_DELETE, &nd);
    iconAdded = FALSE;
    if (icon) DestroyIcon(icon);
    icon = 0;
}

static void draw(void) {
    if (!bits) return;
    BOOL tray = place == P_TRAY;
    int n = W * H, x0 = tray ? 0 : px(6), g = graphicW(), x1 = x0 + g, h = graphicH();
    int y0 = (H - h) / 2, y1 = y0 + h, t = px(4 + size), noClip = 1 << 20;

    fillCol = color == 2 ? textCol : color == 1 ? accent
            : pct >= 85 ? 0xE5484D : pct >= 65 ? 0xF5A524 : 0x30A46C;
    for (int i = 0; i < n; i++) bits[i] = tray ? 0 : 0x01000000;   // almost invisible, but clickable

    BOOL under = graphic == G_BARUNDER && text && !tray;
    int base = (H + capH) / 2;
    if (under) {
        t = px(3 + size / 2);
        base -= (t + px(4)) / 2;
        x1 = W - x0;
    }
    if (tray) t = H * 6 / 16;
    if (tray && !graphic) drawText((W - textW) / 2, base, TRUE);
    if (!tray && text) drawText(g ? x1 + px(6) : x0, base, !g);

    switch (graphic) {
    case G_BARUNDER: case G_BAR: {
        int y = under ? base + px(4) : (H - t) / 2;
        rrect(x0, y, x1, y + t, t / 2, noClip, 0, textCol, TRACK);
        rrect(x0, y, x1, y + t, t / 2, x0 * 8 + (x1 - x0) * 8 * pct / 100, 0, fillCol, 255);
        break;
    }
    case G_VBAR:
        rrect(x0, y0, x1, y1, px(2), noClip, 0, textCol, TRACK);
        rrect(x0, y0, x1, y1, px(2), noClip, y1 * 8 - h * 8 * pct / 100, fillCol, 255);
        break;
    case G_BLOCKS: {
        int bh = h * 2 / 3, y = (H - bh) / 2, cnt = tray ? 5 : 10, gap = px(tray ? 1 : 2);
        int lit = (pct * cnt + 50) / 100;
        for (int i = 0; i < cnt; i++) {
            int w = (g - (cnt - 1) * gap) / cnt;
            if (w < 1) w = 1;
            int x = x0 + i * (w + gap) + (tray ? (g - cnt * w - (cnt - 1) * gap) / 2 : 0);
            fillRect(x, y, x + w, y + bh, i < lit ? fillCol : textCol, i < lit ? 255 : TRACK);
        }
        break;
    }
    case G_RING:  dial(x0, y0, h, px(3 + size / 2), FALSE); break;
    case G_GAUGE: dial(x0, y0 + (tray ? 0 : px(1)), h, px(3 + size / 2), TRUE); break;
    case G_PIE:   dial(x0, y0, h, h, FALSE); break;
    case G_AREA: case G_LINE: {
        int lw = px(3) * 8;                             // 1.5 px line
        fillRect(x0, y0, x1, y1, textCol, 26);
        for (int x = 0; x < g; x++) {
            int a = curve(x, g, h), b = x + 1 < g ? curve(x + 1, g, h) : a;
            if (a < 0) continue;
            if (graphic == G_AREA) vspan(x0 + x, y1 * 16 - a, y1 * 16, fillCol, 110);
            int hi = a > b ? a : b, lo = a > b ? b : a, top = y1 * 16 - hi - lw / 2;
            if (top < y0 * 16) top = y0 * 16;
            int bot = y1 * 16 - lo + lw / 2;
            if (bot > y1 * 16) bot = y1 * 16;
            vspan(x0 + x, top, bot, fillCol, 255);
        }
        break;
    }
    case G_COLS: {                                      // one column per reading, newest right
        int w = px(3), step = w + px(1), i = histLen - 1;
        for (int x = x1 - w; x >= x0; x -= step, i--) {
            fillRect(x, y0, x + w, y1, textCol, 26);
            if (i >= 0)
                for (int k = 0; k < w; k++)
                    vspan(x + k, y1 * 16 - h * 16 * hist[i] / 100, y1 * 16, fillCol, 255);
        }
        break;
    }
    }

    needDraw = FALSE;
    if (tray) { showIcon(); return; }
    POINT src = { 0, 0 };
    SIZE ws = { W, H };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(wnd, 0, 0, &ws, dc, &src, 0, &bf, ULW_ALPHA);
}

// ---------- live update ----------
static void sample(void) {
    MEMORYSTATUSEX m = { sizeof m };
    GlobalMemoryStatusEx(&m);
    DWORDLONG used = m.ullTotalPhys - m.ullAvailPhys;
    int p = (int)((used * 100 + m.ullTotalPhys / 2) / m.ullTotalPhys);
    DWORD t = (DWORD)((used * 10 + (1u << 29)) >> 30);
    DWORD tot = (DWORD)((m.ullTotalPhys + (1u << 29)) >> 30);
    if (tot != totalGB) { totalGB = tot; needLayout = TRUE; }
    if ((p == 100) != (pct == 100)) needLayout = TRUE;
    if (p != pct || t != usedTenths) { pct = p; usedTenths = t; needDraw = TRUE; }
    if (histLen == HIST) {
        for (int i = 1; i < HIST; i++) hist[i - 1] = hist[i];
        histLen--;
    }
    hist[histLen++] = (BYTE)p;
    if (graphic >= G_AREA) needDraw = TRUE;
}

static void checkTheme(void) {
    BOOL l = regDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      L"SystemUsesLightTheme", 0) != 0;
    DWORD c = regDword(L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", 0xFFD47800);
    DWORD rgb = (c & 0xFF) << 16 | (c & 0xFF00) | (c >> 16 & 0xFF);
    DWORD tc = l ? 0x1A1A1A : 0xFFFFFF;
    if (l != light || rgb != accent || tc != textCol) {
        light = l; accent = rgb; textCol = tc;
        needDraw = TRUE;
    }
}

// Create the window if needed, keep it beside the tray, repaint if something changed.
static void refresh(void) {
    RECT bar, tray;
    HWND tb = FindWindowW(L"Shell_TrayWnd", 0);
    if (!tb) return;                                    // Explorer not up yet; retry next tick
    if (place == P_TRAY) {
        if (IsWindow(wnd)) DestroyWindow(wnd);
        int d = GetDpiForWindow(tb);
        if (d != dpi) { dpi = d; needLayout = TRUE; }
        if (needLayout) layout();
        if (needDraw || !iconAdded) draw();
        return;
    }
    removeIcon();
    if (!IsWindow(wnd)) {                               // first run, or Explorer restarted
        dragging = FALSE;
        wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE, APP, APP, WS_CHILD,
                              0, 0, 1, 1, tb, 0, inst, 0);
        if (!wnd) return;
        needLayout = TRUE;
    }
    GetWindowRect(tb, &bar);
    HWND tn = FindWindowExW(tb, 0, L"TrayNotifyWnd", 0);
    if (!tn || !GetWindowRect(tn, &tray)) tray.left = bar.right;

    int d = GetDpiForWindow(tb), bh = bar.bottom - bar.top;
    if (d != dpi || bh != barH) { dpi = d; barH = bh; needLayout = TRUE; }
    if (needLayout) layout();
    if (needDraw) draw();

    int maxX = tray.left - bar.left - W, x = maxX - px(offset);
    if (x < 0) x = 0;
    if (x > maxX) x = maxX;
    if (x != posX || GetWindow(wnd, GW_HWNDPREV) || !IsWindowVisible(wnd)) {
        posX = x;
        SetWindowPos(wnd, HWND_TOP, x, 0, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

static void CALLBACK tick(HWND h, UINT m, UINT_PTR id, DWORD t) {
    (void)h; (void)m; (void)id; (void)t;
    sample();
    checkTheme();
    refresh();
}

static UINT_PTR timer;
static void startTimer(void) {
    if (timer) KillTimer(0, timer);
    timer = SetTimer(0, 0, rateMs[rate], tick);
}

// ---------- menu ----------
static void command(int id) {
    if (id >= ID_GRAPHIC && id < ID_GRAPHIC + G_COUNT) {
        saveInt(L"Graphic", graphic = id - ID_GRAPHIC);
        if (!graphic && !text) saveInt(L"Text", text = T_PERCENT);      // never show nothing
    }
    else if (id >= ID_TEXT && id < ID_TEXT + T_COUNT) {
        saveInt(L"Text", text = id - ID_TEXT);
        if (!graphic && !text) saveInt(L"Graphic", graphic = G_RING);
    }
    else if (id >= ID_LENGTH && id < ID_LENGTH + 4) saveInt(L"Length2", length = id - ID_LENGTH);
    else if (id >= ID_PLACE && id < ID_PLACE + 2)   saveInt(L"Place", place = id - ID_PLACE);
    else if (id == ID_BOLD)                         saveInt(L"Bold", bold = !bold);
    else if (id >= ID_SIZE && id < ID_SIZE + 4)     saveInt(L"Size", size = id - ID_SIZE);
    else if (id >= ID_COLOR && id < ID_COLOR + 3)   saveInt(L"Color", color = id - ID_COLOR);
    else if (id >= ID_RATE && id < ID_RATE + 4) {
        saveInt(L"Rate", rate = id - ID_RATE);
        histLen = 0;
        startTimer();
    }
    else if (id == ID_AUTOSTART) setAutostart(!autostartOn());
    else if (id == ID_RESETPOS)  saveInt(L"Offset", offset = 0);
    else if (id == ID_EXIT)      { PostQuitMessage(0); return; }
    else return;
    needLayout = TRUE;
    refresh();
}

static void addSub(HMENU m, const WCHAR *title, const WCHAR *const *names, int n, int base, int cur, BOOL on) {
    HMENU s = CreatePopupMenu();
    for (int i = 0; i < n; i++) AppendMenuW(s, MF_STRING, base + i, names[i]);
    CheckMenuRadioItem(s, base, base + n - 1, base + cur, MF_BYCOMMAND);
    AppendMenuW(m, MF_POPUP | (on ? 0 : MF_GRAYED), (UINT_PTR)s, title);
}

static void trim(void) { SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1); }

static void showMenu(void) {
    POINT p;
    HMENU m = CreatePopupMenu();
    BOOL panel = place == P_PANEL;                      // a tray icon has one fixed size
    addSub(m, L"Location", placeNames, 2, ID_PLACE, place, TRUE);
    addSub(m, L"Graphic", graphicNames, G_COUNT, ID_GRAPHIC, graphic, TRUE);
    addSub(m, L"Text", textNames, T_COUNT, ID_TEXT, text, panel);
    addSub(m, L"Size", sizeNames, 4, ID_SIZE, size, panel);
    addSub(m, L"Bar / graph length", lengthNames, 4, ID_LENGTH, length,
           panel || graphic == G_AREA || graphic == G_LINE);
    addSub(m, L"Colour", colorNames, 3, ID_COLOR, color, TRUE);
    addSub(m, L"Update every", rateNames, 4, ID_RATE, rate, TRUE);
    AppendMenuW(m, MF_STRING | (bold ? MF_CHECKED : 0), ID_BOLD, L"Bold text");
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING | (autostartOn() ? MF_CHECKED : 0), ID_AUTOSTART, L"Start with Windows");
    AppendMenuW(m, MF_STRING | (offset && panel ? 0 : MF_GRAYED), ID_RESETPOS, L"Reset position");
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING, ID_EXIT, L"Exit");

    // A foreground top-level owner is needed so clicking elsewhere closes the menu.
    GetCursorPos(&p);
    SetForegroundWindow(host);
    int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, p.x, p.y, 0, host, 0);
    DestroyMenu(m);
    if (id) command(id);
    trim();
}

static LRESULT CALLBACK hostProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_TRAY) {
        if (l == WM_RBUTTONUP) showMenu();
        return 0;
    }
    if (msg == WM_COMMAND) { command(LOWORD(w)); return 0; }
    if (msg == msgTaskbarCreated && msg) {              // Explorer restarted
        iconAdded = FALSE;
        refresh();
    }
    return DefWindowProcW(h, msg, w, l);
}

static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    POINT p;
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_COMMAND:
        command(LOWORD(w));
        return 0;
    case WM_RBUTTONUP:
        showMenu();
        return 0;
    case WM_LBUTTONDOWN:                                // drag sideways to move
        GetCursorPos(&p);
        dragging = TRUE;
        dragMoved = FALSE;
        dragStartX = p.x;
        dragStartOff = offset;
        SetCapture(h);
        return 0;
    case WM_MOUSEMOVE:
        if (!dragging) return 0;
        GetCursorPos(&p);
        if (!dragMoved && p.x - dragStartX < 4 && dragStartX - p.x < 4) return 0;
        dragMoved = TRUE;
        offset = dragStartOff + MulDiv(dragStartX - p.x, 96, dpi);
        if (offset < 0) offset = 0;
        refresh();
        return 0;
    case WM_LBUTTONUP:
        proc(h, WM_MOUSEMOVE, w, l);                    // apply the final position
        if (dragging) ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        if (dragging && dragMoved) saveInt(L"Offset", offset);
        dragging = FALSE;
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

void entry(void) {
    MSG m;
    CreateMutexW(0, FALSE, L"Local\\RamMeter.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) ExitProcess(0);

    inst = GetModuleHandleW(0);
    int n = GetModuleFileNameW(0, exePath, MAX_PATH);
    lstrcpyW(iniPath, exePath);
    lstrcpyW(iniPath + n - 3, L"ini");

    if (GetFileAttributesW(iniPath) == INVALID_FILE_ATTRIBUTES) {   // first run
        saveInt(L"Graphic", graphic);
        setAutostart(TRUE);
    }
    graphic = loadInt(L"Graphic", graphic, G_COUNT);
    text   = loadInt(L"Text", text, T_COUNT);
    if (!graphic && !text) text = T_PERCENT;
    length = loadInt(L"Length2", loadInt(L"Length", length - 1, 3) + 1, 4);
    place  = loadInt(L"Place", place, 2);
    bold   = loadInt(L"Bold", bold, 2);
    size   = loadInt(L"Size", size, 4);
    color  = loadInt(L"Color", color, 3);
    rate   = loadInt(L"Rate", rate, 4);
    offset = loadInt(L"Offset", 0, 10000);

    WNDCLASSW wc = { .lpfnWndProc = proc, .hInstance = inst, .lpszClassName = APP,
                     .hCursor = LoadCursorW(0, (LPCWSTR)IDC_ARROW) };
    RegisterClassW(&wc);
    wc.lpfnWndProc = hostProc;
    wc.lpszClassName = L"RamMeterHost";
    RegisterClassW(&wc);
    msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    host = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, APP, WS_POPUP, 0, 0, 0, 0, 0, 0, inst, 0);

    tick(0, 0, 0, 0);
    startTimer();
    trim();
    while (GetMessageW(&m, 0, 0, 0) > 0) DispatchMessageW(&m);
    removeIcon();
    if (IsWindow(wnd)) DestroyWindow(wnd);
    ExitProcess(0);
}
