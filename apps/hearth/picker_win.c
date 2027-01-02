#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <objbase.h>
#include <shobjidl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define PICKER_MAX_PATH 131072u
#define PICKER_MAX_TITLE 4096u
#define PICKER_MAX_RESULTS 64u
#define PICKER_TOKEN_LIMIT (1ULL << 61)
#define PICKER_TOKEN_MASK (PICKER_TOKEN_LIMIT - 1ULL)
#define PICKER_CANCEL_POLL_MS 50u
#define PICKER_STOP_WAIT_MS 2000u
#define PICKER_STATUS_PICKED 0u
#define PICKER_STATUS_CANCELLED 1u
#define PICKER_STATUS_UNAVAILABLE 2u
#define PICKER_STATUS_FAILED 3u

extern void *ui_win_hwnd_for_host(uint64_t host);
extern void blood_win_wake_ui(void);

typedef struct PickerEvent {
    uint64_t raw;
    struct PickerEvent *next;
} PickerEvent;

typedef struct PickerResult {
    uint64_t token;
    uint8_t *bytes;
    size_t len;
    struct PickerResult *next;
} PickerResult;

typedef struct PickerJob {
    uint64_t token;
    HWND owner;
    wchar_t *title;
    bool sound;
    bool cancelled;
    struct PickerJob *next;
} PickerJob;

static SRWLOCK picker_lock = SRWLOCK_INIT;
static PickerJob *job_head = NULL;
static PickerEvent *event_head = NULL;
static PickerEvent *event_tail = NULL;
static PickerResult *result_head = NULL;
static unsigned int result_count = 0;
static bool picker_stopping = false;
static _Thread_local PickerJob *shown_job = NULL;
static _Thread_local IFileOpenDialog *shown_dialog = NULL;

static void emit_event(uint64_t token, unsigned status) {
    if (token == 0 || (token & ~PICKER_TOKEN_MASK) != 0) {
        return;
    }
    PickerEvent *event = malloc(sizeof(*event));
    if (!event) {
        return;
    }
    event->raw = (token & PICKER_TOKEN_MASK) | ((uint64_t)status << 61);
    event->next = NULL;
    AcquireSRWLockExclusive(&picker_lock);
    if (event_tail) {
        event_tail->next = event;
        event_tail = event;
    } else {
        event_head = event;
        event_tail = event;
    }
    ReleaseSRWLockExclusive(&picker_lock);
    blood_win_wake_ui();
}

static bool store_result(uint64_t token, const char *path, size_t len) {
    if (!path || len == 0 || len > PICKER_MAX_PATH) {
        return false;
    }
    uint8_t *bytes = malloc(len);
    if (!bytes) {
        return false;
    }
    memcpy(bytes, path, len);
    PickerResult *entry = malloc(sizeof(*entry));
    if (!entry) {
        free(bytes);
        return false;
    }
    entry->token = token;
    entry->bytes = bytes;
    entry->len = len;
    entry->next = NULL;
    AcquireSRWLockExclusive(&picker_lock);
    PickerResult *existing = result_head;
    PickerResult *existing_prev = NULL;
    while (existing && existing->token != token) {
        existing_prev = existing;
        existing = existing->next;
    }
    if (existing) {
        PickerResult *next = existing->next;
        if (existing_prev) {
            existing_prev->next = next;
        } else {
            result_head = next;
        }
        free(existing->bytes);
        free(existing);
        result_count--;
    }
    if (result_count >= PICKER_MAX_RESULTS && result_head) {
        PickerResult *prev = NULL;
        PickerResult *oldest = result_head;
        while (oldest->next) {
            prev = oldest;
            oldest = oldest->next;
        }
        if (prev) {
            prev->next = NULL;
        } else {
            result_head = NULL;
        }
        free(oldest->bytes);
        free(oldest);
        result_count--;
    }
    entry->next = result_head;
    result_head = entry;
    result_count++;
    ReleaseSRWLockExclusive(&picker_lock);
    return true;
}

static void free_job(PickerJob *job) {
    if (!job) {
        return;
    }
    free(job->title);
    free(job);
}

static void remove_job(PickerJob *job) {
    AcquireSRWLockExclusive(&picker_lock);
    PickerJob *prev = NULL;
    PickerJob *entry = job_head;
    while (entry && entry != job) {
        prev = entry;
        entry = entry->next;
    }
    if (entry) {
        if (prev) {
            prev->next = entry->next;
        } else {
            job_head = entry->next;
        }
    }
    ReleaseSRWLockExclusive(&picker_lock);
}

static bool job_is_cancelled(PickerJob *job) {
    AcquireSRWLockShared(&picker_lock);
    bool cancelled = job->cancelled || picker_stopping;
    ReleaseSRWLockShared(&picker_lock);
    return cancelled;
}

static wchar_t *copy_title(const uint8_t *bytes, size_t len) {
    wchar_t *out = NULL;
    if (!bytes || len == 0) {
        out = calloc(1, sizeof(wchar_t));
        return out;
    }
    if (len > PICKER_MAX_TITLE) {
        return NULL;
    }
    int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)bytes, (int)len, NULL, 0);
    if (needed <= 0) {
        return NULL;
    }
    out = malloc(((size_t)needed + 1u) * sizeof(wchar_t));
    if (!out) {
        return NULL;
    }
    int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)bytes, (int)len, out, needed);
    if (written != needed) {
        free(out);
        return NULL;
    }
    out[written] = L'\0';
    return out;
}

static bool convert_path(const wchar_t *wide, char **out, size_t *out_len) {
    if (!wide || wide[0] == L'\0') {
        return false;
    }
    size_t wide_len = wcslen(wide);
    if (wide_len > 32767u) {
        return false;
    }
    int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, (int)wide_len, NULL, 0, NULL, NULL);
    if (needed <= 0 || (size_t)needed > PICKER_MAX_PATH) {
        return false;
    }
    char *bytes = malloc((size_t)needed + 1u);
    if (!bytes) {
        return false;
    }
    int written = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, (int)wide_len, bytes, needed, NULL, NULL);
    if (written != needed || written <= 0) {
        free(bytes);
        return false;
    }
    bytes[written] = '\0';
    bool drive = written >= 3 && bytes[1] == ':' && (bytes[2] == '\\' || bytes[2] == '/');
    bool unc = written >= 2 && bytes[0] == '\\' && bytes[1] == '\\';
    if (!drive && !unc) {
        free(bytes);
        return false;
    }
    DWORD attributes = GetFileAttributesW(wide);
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        free(bytes);
        return false;
    }
    *out = bytes;
    *out_len = (size_t)written;
    return true;
}

static void CALLBACK close_when_cancelled(HWND window, UINT message, UINT_PTR timer, DWORD now) {
    (void)window;
    (void)message;
    (void)timer;
    (void)now;
    if (shown_dialog && job_is_cancelled(shown_job)) {
        IFileOpenDialog_Close(shown_dialog, HRESULT_FROM_WIN32(ERROR_CANCELLED));
    }
}

static HRESULT show_dialog(PickerJob *job, IFileOpenDialog *dialog) {
    shown_job = job;
    shown_dialog = dialog;
    UINT_PTR timer = SetTimer(NULL, 0, PICKER_CANCEL_POLL_MS, close_when_cancelled);
    HRESULT shown = IFileOpenDialog_Show(dialog, job->owner);
    if (timer) {
        KillTimer(NULL, timer);
    }
    shown_dialog = NULL;
    shown_job = NULL;
    return shown;
}

static bool configure_dialog(PickerJob *job, IFileOpenDialog *dialog) {
    static const COMDLG_FILTERSPEC image_filters[3] = {
        { L"Images (*.png; *.jpg; *.jpeg)", L"*.png;*.jpg;*.jpeg" },
        { L"PNG images (*.png)", L"*.png" },
        { L"JPEG images (*.jpg; *.jpeg)", L"*.jpg;*.jpeg" }
    };
    static const COMDLG_FILTERSPEC sound_filters[1] = {
        { L"Sounds (*.wav; *.mp3)", L"*.wav;*.mp3" }
    };
    const COMDLG_FILTERSPEC *filters = job->sound ? sound_filters : image_filters;
    UINT filter_count = job->sound ? 1u : 3u;
    DWORD options = 0;
    if (FAILED(IFileOpenDialog_GetOptions(dialog, &options))) {
        return false;
    }
    options |= FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST;
    return SUCCEEDED(IFileOpenDialog_SetOptions(dialog, options))
        && SUCCEEDED(IFileOpenDialog_SetTitle(dialog, job->title))
        && SUCCEEDED(IFileOpenDialog_SetFileTypes(dialog, filter_count, filters))
        && SUCCEEDED(IFileOpenDialog_SetFileTypeIndex(dialog, 1));
}

static bool store_choice(PickerJob *job, IFileOpenDialog *dialog) {
    IShellItem *item = NULL;
    if (FAILED(IFileOpenDialog_GetResult(dialog, &item)) || !item) {
        return false;
    }
    PWSTR wide_path = NULL;
    char *path = NULL;
    size_t path_len = 0;
    bool stored = SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &wide_path))
        && convert_path(wide_path, &path, &path_len)
        && store_result(job->token, path, path_len);
    free(path);
    CoTaskMemFree(wide_path);
    IShellItem_Release(item);
    return stored;
}

static unsigned ask_for_file(PickerJob *job) {
    IFileOpenDialog *dialog = NULL;
    HRESULT created = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
        &IID_IFileOpenDialog, (void **)&dialog);
    if (FAILED(created) || !dialog) {
        return PICKER_STATUS_UNAVAILABLE;
    }
    unsigned status = PICKER_STATUS_UNAVAILABLE;
    if (configure_dialog(job, dialog)) {
        HRESULT shown = show_dialog(job, dialog);
        if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED) || job_is_cancelled(job)) {
            status = PICKER_STATUS_CANCELLED;
        } else if (SUCCEEDED(shown) && store_choice(job, dialog)) {
            status = PICKER_STATUS_PICKED;
        } else {
            status = PICKER_STATUS_FAILED;
        }
    }
    IFileOpenDialog_Release(dialog);
    return status;
}

static DWORD WINAPI picker_worker_thread(LPVOID param) {
    PickerJob *job = (PickerJob *)param;
    unsigned status = PICKER_STATUS_CANCELLED;
    if (!job_is_cancelled(job)) {
        status = PICKER_STATUS_UNAVAILABLE;
        if (SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
            status = ask_for_file(job);
            CoUninitialize();
        }
    }
    emit_event(job->token, status);
    remove_job(job);
    free_job(job);
    return 0;
}

static bool jobs_running(void) {
    AcquireSRWLockShared(&picker_lock);
    bool running = job_head != NULL;
    ReleaseSRWLockShared(&picker_lock);
    return running;
}

int32_t hearth_picker_start(void) {
    return -1;
}

void hearth_picker_stop(void) {
    AcquireSRWLockExclusive(&picker_lock);
    picker_stopping = true;
    for (PickerJob *job = job_head; job; job = job->next) {
        job->cancelled = true;
    }
    ReleaseSRWLockExclusive(&picker_lock);
    ULONGLONG deadline = GetTickCount64() + PICKER_STOP_WAIT_MS;
    while (jobs_running() && GetTickCount64() < deadline) {
        MSG message;
        (void)MsgWaitForMultipleObjectsEx(0, NULL, 10, QS_SENDMESSAGE, 0);
        (void)PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    }
}

uint64_t hearth_picker_open(uint64_t token, uint64_t host, const uint8_t *title, size_t title_len, uint64_t sound) {
    if (token == 0 || token > PICKER_TOKEN_MASK) {
        return 0;
    }
    if (title_len > 0 && !title) {
        return 0;
    }
    if (host == 0) {
        return 0;
    }
    void *owner = ui_win_hwnd_for_host(host);
    if (!owner) {
        return 0;
    }
    PickerJob *job = malloc(sizeof(*job));
    if (!job) {
        return 0;
    }
    job->token = token;
    job->owner = (HWND)owner;
    job->title = copy_title(title, title_len);
    job->sound = sound != 0;
    job->cancelled = false;
    job->next = NULL;
    if (!job->title) {
        free(job);
        return 0;
    }
    AcquireSRWLockExclusive(&picker_lock);
    if (picker_stopping) {
        ReleaseSRWLockExclusive(&picker_lock);
        free_job(job);
        return 0;
    }
    job->next = job_head;
    job_head = job;
    ReleaseSRWLockExclusive(&picker_lock);
    HANDLE thread = CreateThread(NULL, 0, picker_worker_thread, job, 0, NULL);
    if (!thread) {
        remove_job(job);
        free_job(job);
        return 0;
    }
    CloseHandle(thread);
    return 1;
}

void hearth_picker_cancel(uint64_t token) {
    if (token == 0 || token > PICKER_TOKEN_MASK) {
        return;
    }
    AcquireSRWLockExclusive(&picker_lock);
    for (PickerJob *job = job_head; job; job = job->next) {
        if (job->token == token) {
            job->cancelled = true;
            break;
        }
    }
    ReleaseSRWLockExclusive(&picker_lock);
}

uint64_t hearth_picker_take(uint64_t *out, size_t cap) {
    if (!out || cap == 0) {
        return 0;
    }
    size_t count = 0;
    AcquireSRWLockExclusive(&picker_lock);
    while (count < cap && event_head) {
        PickerEvent *event = event_head;
        event_head = event->next;
        out[count++] = event->raw;
        free(event);
    }
    if (!event_head) {
        event_tail = NULL;
    }
    ReleaseSRWLockExclusive(&picker_lock);
    return (uint64_t)count;
}

uint64_t hearth_picker_result_len(uint64_t token) {
    uint64_t len = 0;
    AcquireSRWLockShared(&picker_lock);
    for (PickerResult *entry = result_head; entry; entry = entry->next) {
        if (entry->token == token) {
            len = entry->len;
            break;
        }
    }
    ReleaseSRWLockShared(&picker_lock);
    return len;
}

uint64_t hearth_picker_result_copy(uint64_t token, uint8_t *out, size_t cap) {
    if (!out || cap == 0) {
        return 0;
    }
    uint64_t copied = 0;
    AcquireSRWLockShared(&picker_lock);
    for (PickerResult *entry = result_head; entry; entry = entry->next) {
        if (entry->token == token) {
            size_t n = entry->len < cap ? entry->len : cap;
            memcpy(out, entry->bytes, n);
            copied = (uint64_t)n;
            break;
        }
    }
    ReleaseSRWLockShared(&picker_lock);
    return copied;
}

void hearth_picker_result_free(uint64_t token) {
    AcquireSRWLockExclusive(&picker_lock);
    PickerResult *prev = NULL;
    PickerResult *entry = result_head;
    while (entry && entry->token != token) {
        prev = entry;
        entry = entry->next;
    }
    if (entry) {
        if (prev) {
            prev->next = entry->next;
        } else {
            result_head = entry->next;
        }
        free(entry->bytes);
        free(entry);
        result_count--;
    }
    ReleaseSRWLockExclusive(&picker_lock);
}
