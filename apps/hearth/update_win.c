#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define HEARTH_PATH_CHARS 32768u
#define HEARTH_UPDATE_MAX_BYTES (64ull * 1024ull * 1024ull)

typedef struct UpdateRecord {
    WCHAR path[HEARTH_PATH_CHARS];
    DWORD volume;
    DWORD index_high;
    DWORD index_low;
    int32_t ready;
} UpdateRecord;

static UpdateRecord update;

static int32_t read_identity(const WCHAR *path, DWORD *volume, DWORD *high, DWORD *low) {
    HANDLE file = CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION info;
    int32_t ok = GetFileInformationByHandle(file, &info) != 0;
    CloseHandle(file);
    if (!ok || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) != 0) return 0;
    *volume = info.dwVolumeSerialNumber;
    *high = info.nFileIndexHigh;
    *low = info.nFileIndexLow;
    return 1;
}

static int32_t target_matches(void) {
    DWORD volume, high, low;
    return read_identity(update.path, &volume, &high, &low)
        && volume == update.volume && high == update.index_high && low == update.index_low;
}

static int32_t write_all(HANDLE file, const uint8_t *bytes, uint64_t size) {
    while (size > 0) {
        DWORD chunk = size > 0x100000ull ? 0x100000u : (DWORD)size;
        DWORD wrote = 0;
        if (!WriteFile(file, bytes, chunk, &wrote, NULL) || wrote == 0) return 0;
        bytes += wrote;
        size -= wrote;
    }
    return 1;
}

static void discard_staging(HANDLE file) {
    FILE_DISPOSITION_INFO disposition = { .DeleteFile = TRUE };
    SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition));
    CloseHandle(file);
}

static int32_t place_staged(HANDLE staged, const WCHAR *target) {
    size_t chars = wcslen(target);
    size_t bytes = sizeof(FILE_RENAME_INFO) + chars * sizeof(WCHAR);
    FILE_RENAME_INFO *info = calloc(1, bytes);
    if (!info) return 0;
    info->ReplaceIfExists = FALSE;
    info->FileNameLength = (DWORD)(chars * sizeof(WCHAR));
    memcpy(info->FileName, target, (chars + 1) * sizeof(WCHAR));
    int32_t ok = SetFileInformationByHandle(staged, FileRenameInfo, info, (DWORD)bytes) != 0;
    free(info);
    return ok;
}

static int32_t backup_running(const WCHAR *target, WCHAR *backup) {
    int count = swprintf(backup, HEARTH_PATH_CHARS, L"%ls.old", target);
    if (count > 0 && (size_t)count < HEARTH_PATH_CHARS && MoveFileExW(target, backup, 0)) return 1;
    count = swprintf(backup, HEARTH_PATH_CHARS, L"%ls.old.%lu.%llu", target,
        (unsigned long)GetCurrentProcessId(), (unsigned long long)GetTickCount64());
    if (count <= 0 || (size_t)count >= HEARTH_PATH_CHARS) return 0;
    return MoveFileExW(target, backup, 0) != 0;
}

int32_t hearth_update_prepare(void) {
    if (update.ready) return 1;
    DWORD length = GetModuleFileNameW(NULL, update.path, HEARTH_PATH_CHARS);
    if (length == 0 || length >= HEARTH_PATH_CHARS) return 0;
    if (!read_identity(update.path, &update.volume, &update.index_high, &update.index_low)) return 0;
    update.ready = 1;
    return 1;
}

int32_t hearth_update_install(const uint8_t *bytes, uint64_t size) {
    if (!update.ready || !bytes || size == 0 || size > HEARTH_UPDATE_MAX_BYTES) return 0;
    WCHAR *sibling = malloc(HEARTH_PATH_CHARS * sizeof(WCHAR));
    if (!sibling) return 0;
    WCHAR lock_name[64];
    int count = swprintf(lock_name, 64, L"Local\\HearthUpdate-%08lx-%08lx-%08lx",
        (unsigned long)update.volume, (unsigned long)update.index_high, (unsigned long)update.index_low);
    if (count <= 0 || (size_t)count >= 64) {
        free(sibling);
        return 0;
    }
    HANDLE lock = CreateMutexW(NULL, FALSE, lock_name);
    if (!lock) {
        free(sibling);
        return 0;
    }
    DWORD wait = WaitForSingleObject(lock, 0);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        CloseHandle(lock);
        free(sibling);
        return 0;
    }
    int32_t result = 0;
    HANDLE staged = INVALID_HANDLE_VALUE;
    if (!target_matches()) goto done;
    count = swprintf(sibling, HEARTH_PATH_CHARS, L"%ls.new.%lu.%llu", update.path,
        (unsigned long)GetCurrentProcessId(), (unsigned long long)GetTickCount64());
    if (count <= 0 || (size_t)count >= HEARTH_PATH_CHARS) goto done;
    staged = CreateFileW(sibling, GENERIC_WRITE | DELETE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (staged == INVALID_HANDLE_VALUE) goto done;
    if (!write_all(staged, bytes, size) || !FlushFileBuffers(staged)) goto discard;
    if (!target_matches()) goto discard;
    if (!backup_running(update.path, sibling)) goto discard;
    if (!place_staged(staged, update.path)) {
        discard_staging(staged);
        staged = INVALID_HANDLE_VALUE;
        MoveFileExW(sibling, update.path, 0);
        goto done;
    }
    CloseHandle(staged);
    staged = INVALID_HANDLE_VALUE;
    result = 1;
    goto done;
discard:
    discard_staging(staged);
done:
    ReleaseMutex(lock);
    CloseHandle(lock);
    free(sibling);
    return result;
}
