#include <windows.h>

namespace
{
constexpr wchar_t kWindowClassName[] = L"Project139MainWindow";
constexpr wchar_t kWindowTitle[] = L"Project139 - HDF / VHD Manager";

constexpr int ID_FILE_CREATE = 1001;
constexpr int ID_FILE_OPEN = 1002;
constexpr int ID_FILE_CLOSE = 1003;
constexpr int ID_FILE_SAVE = 1004;
constexpr int ID_FILE_SAVE_AS = 1005;
constexpr int ID_FILE_EXIT = 1006;
constexpr int ID_HELP_ABOUT = 1101;

HWND g_imagesPanel = nullptr;
HWND g_diskInfoPanel = nullptr;
HWND g_partitionsPanel = nullptr;
HWND g_statusBar = nullptr;

void ShowNotImplemented(HWND hwnd, const wchar_t* operation)
{
    wchar_t message[256]{};
    wsprintfW(
        message,
        L"%s is part of the planned image-management interface.\n\n"
        L"The disk-image engine has not been added yet.",
        operation
    );
    MessageBoxW(hwnd, message, kWindowTitle, MB_OK | MB_ICONINFORMATION);
}

HMENU CreateMainMenu()
{
    HMENU menu = CreateMenu();
    HMENU fileMenu = CreatePopupMenu();
    HMENU helpMenu = CreatePopupMenu();

    AppendMenuW(fileMenu, MF_STRING, ID_FILE_CREATE, L"&Create image...");
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_OPEN, L"&Open image...");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_CLOSE, L"&Close image");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_SAVE, L"&Save");
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_SAVE_AS, L"Save &As...");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_EXIT, L"E&xit");

    AppendMenuW(helpMenu, MF_STRING, ID_HELP_ABOUT, L"&About Project139");

    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(fileMenu), L"&File");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(helpMenu), L"&Help");
    return menu;
}

HWND CreatePanel(HWND parent, const wchar_t* title, int id)
{
    return CreateWindowExW(
        0,
        L"STATIC",
        title,
        WS_CHILD | WS_VISIBLE | WS_BORDER | SS_LEFT | SS_NOPREFIX,
        0, 0, 100, 100,
        parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr),
        nullptr
    );
}

void LayoutChildren(HWND hwnd)
{
    RECT client{};
    GetClientRect(hwnd, &client);

    const int margin = 10;
    const int gap = 8;
    const int statusHeight = 24;
    const int leftWidth = 250;
    const int topHeight = 170;
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    const int contentHeight = height - statusHeight - margin * 2 - gap;
    const int rightX = margin + leftWidth + gap;
    const int rightWidth = width - rightX - margin;
    const int topY = margin;
    const int bottomY = topY + topHeight + gap;
    const int bottomHeight = contentHeight - topHeight - gap;

    MoveWindow(g_imagesPanel, margin, topY, leftWidth, contentHeight, TRUE);
    MoveWindow(g_diskInfoPanel, rightX, topY, rightWidth, topHeight, TRUE);
    MoveWindow(g_partitionsPanel, rightX, bottomY, rightWidth, bottomHeight, TRUE);
    MoveWindow(g_statusBar, margin, height - statusHeight - 4,
        width - margin * 2, statusHeight, TRUE);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_CREATE:
        g_imagesPanel = CreatePanel(hwnd, L"  Attached images\r\n\r\n  No image is open.", 2001);
        g_diskInfoPanel = CreatePanel(
            hwnd,
            L"  Disk information\r\n\r\n  File: -\r\n  Format: -\r\n"
            L"  Type: -\r\n  Capacity: -\r\n  Sector size: 512 bytes\r\n  Total sectors: -",
            2002
        );
        g_partitionsPanel = CreatePanel(
            hwnd,
            L"  Partitions\r\n\r\n  Open a disk image to inspect its partition table.",
            2003
        );
        g_statusBar = CreateWindowExW(
            0, L"STATIC", L"Ready  |  No image  |  LBA: -",
            WS_CHILD | WS_VISIBLE | WS_BORDER | SS_LEFT | SS_CENTERIMAGE,
            0, 0, 100, 24, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr
        );
        LayoutChildren(hwnd);
        return 0;

    case WM_SIZE:
        LayoutChildren(hwnd);
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case ID_FILE_CREATE:
            ShowNotImplemented(hwnd, L"Create image");
            return 0;
        case ID_FILE_OPEN:
            ShowNotImplemented(hwnd, L"Open image");
            return 0;
        case ID_FILE_CLOSE:
            ShowNotImplemented(hwnd, L"Close image");
            return 0;
        case ID_FILE_SAVE:
            ShowNotImplemented(hwnd, L"Save");
            return 0;
        case ID_FILE_SAVE_AS:
            ShowNotImplemented(hwnd, L"Save As");
            return 0;
        case ID_FILE_EXIT:
            DestroyWindow(hwnd);
            return 0;
        case ID_HELP_ABOUT:
            MessageBoxW(
                hwnd,
                L"Project139 - HDF / VHD Manager\r\n"
                L"Standalone Windows disk-image utility.\r\n\r\n"
                L"Image operations are not implemented yet.",
                kWindowTitle,
                MB_OK | MB_ICONINFORMATION
            );
            return 0;
        }
        break;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.hInstance = instance;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.lpszClassName = kWindowClassName;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);

    if (!RegisterClassExW(&windowClass))
        return static_cast<int>(GetLastError());

    HWND hwnd = CreateWindowExW(
        0,
        kWindowClassName,
        kWindowTitle,
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        1180,
        760,
        nullptr,
        nullptr,
        instance,
        nullptr
    );

    if (!hwnd)
        return static_cast<int>(GetLastError());

    SetMenu(hwnd, CreateMainMenu());
    ShowWindow(hwnd, showCommand);
    UpdateWindow(hwnd);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    return static_cast<int>(message.wParam);
}
