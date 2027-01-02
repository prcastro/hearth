#include <windows.h>
#include <tlhelp32.h>
#include <stdint.h>
#include <wchar.h>

#define PATH_CHARS 32768

static WCHAR target_path[PATH_CHARS];
static WCHAR image_path[PATH_CHARS];

typedef struct WindowSearch {
    DWORD pid;
    HWND window;
} WindowSearch;

static BOOL CALLBACK find_main_window(HWND window, LPARAM parameter) {
    WindowSearch *search = (WindowSearch *)parameter;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != search->pid || !IsWindowVisible(window) || GetWindow(window, GW_OWNER)) return TRUE;
    search->window = window;
    return FALSE;
}

int32_t hearth_update_test_click(uint32_t pid) {
    WindowSearch search = { .pid = pid };
    RECT rect;
    SetProcessDPIAware();
    EnumWindows(find_main_window, (LPARAM)&search);
    if (!search.window || !GetClientRect(search.window, &rect)) return 0;
    int dpi = (int)GetDpiForWindow(search.window);
    LPARAM point = MAKELPARAM(MulDiv(30, dpi, 96), rect.bottom - MulDiv(27, dpi, 96));
    PostMessageW(search.window, WM_MOUSEMOVE, 0, point);
    PostMessageW(search.window, WM_LBUTTONDOWN, MK_LBUTTON, point);
    PostMessageW(search.window, WM_LBUTTONUP, 0, point);
    return 1;
}

static BOOL expand_short_names(WCHAR *path) {
    DWORD chars = GetLongPathNameW(path, path, PATH_CHARS);
    return chars > 0 && chars < PATH_CHARS;
}

static BOOL runs_target(HANDLE process) {
    DWORD chars = PATH_CHARS;
    return QueryFullProcessImageNameW(process, 0, image_path, &chars)
        && expand_short_names(image_path)
        && _wcsicmp(image_path, target_path) == 0;
}

void hearth_update_test_stop(const uint8_t *path, size_t size) {
    int chars = MultiByteToWideChar(CP_UTF8, 0, (const char *)path, (int)size, target_path, PATH_CHARS - 1);
    target_path[chars] = 0;
    if (!expand_short_names(target_path)) return;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W entry = { .dwSize = sizeof entry };
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, entry.th32ProcessID);
        if (!process) continue;
        if (runs_target(process) && TerminateProcess(process, 1)) WaitForSingleObject(process, 5000);
        CloseHandle(process);
    }
    CloseHandle(snapshot);
}
