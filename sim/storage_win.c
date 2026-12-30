/*
 * storage_win.c - storage.h for the simulator: the "card" is the folder
 * sdcard next to seqsim.exe (or --card DIR). Deleting or renaming the folder
 * while the program runs = taking the card out.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include "storage.h"
#include "storage_win.h"

static WCHAR root[MAX_PATH], folder[MAX_PATH];
static bool  with_folder;

void storage_win_root(const char *dir, bool create)
{
    MultiByteToWideChar(CP_ACP, 0, dir, -1, root, MAX_PATH);
    _snwprintf(folder, MAX_PATH - 1, L"%ls\\seqh7", root);
    if (create) CreateDirectoryW(root, NULL);
    with_folder = false;
}

static const WCHAR *path(const char *name, WCHAR out[MAX_PATH])
{
    WCHAR w[STORAGE_PATH_BYTES];
    MultiByteToWideChar(CP_UTF8, 0, name, -1, w, STORAGE_PATH_BYTES);
    _snwprintf(out, MAX_PATH - 1, L"%ls\\%ls", folder, w);
    out[MAX_PATH - 1] = 0;
    return out;
}

static bool make_folder(const WCHAR *name) { return CreateDirectoryW(name, NULL) || GetLastError() == ERROR_ALREADY_EXISTS; }

storage_state_t storage_state(void)
{
    DWORD a = root[0] ? GetFileAttributesW(root) : INVALID_FILE_ATTRIBUTES;
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) {
        with_folder = false;
        return STORAGE_NO_CARD;
    }
    WCHAR p[MAX_PATH];
    if (!with_folder) with_folder = make_folder(folder) && make_folder(path(STORAGE_PROJECTS, p)) && make_folder(path(STORAGE_MIDI, p)) && make_folder(path(STORAGE_STYLES, p));
    return with_folder ? STORAGE_READY : STORAGE_ERROR;
}

int storage_list(const char *folder_name, storage_file_t *f, int max)
{
    char all[STORAGE_PATH_BYTES];
    WCHAR p[MAX_PATH];
    WIN32_FIND_DATAW d;
    int n = 0;
    snprintf(all, sizeof all, folder_name[0] ? "%s/*" : "%s*", folder_name);
    HANDLE h = FindFirstFileW(path(all, p), &d);
    if (h == INVALID_HANDLE_VALUE) return -1;
    do {
        bool is_folder = (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (n >= max || (is_folder && ((d.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) || !wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")))) continue;
        if (WideCharToMultiByte(CP_UTF8, 0, d.cFileName, -1, f[n].name, STORAGE_NAME_BYTES, NULL, NULL) == 0) continue;
        f[n].folder = is_folder;
        f[n++].size = d.nFileSizeLow;
    } while (FindNextFileW(h, &d));
    FindClose(h);
    return n;
}

int32_t storage_read(const char *name, uint8_t *buf, uint32_t cap)
{
    WCHAR p[MAX_PATH];
    DWORD got = 0;
    HANDLE h = CreateFileW(path(name, p), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    DWORD size = GetFileSize(h, NULL);
    bool ok = size <= cap && ReadFile(h, buf, size, &got, NULL) && got == size;
    CloseHandle(h);
    return ok ? (int32_t)size : -1;
}

bool storage_write(const char *name, const uint8_t *buf, uint32_t n)
{
    WCHAR p[MAX_PATH];
    DWORD put = 0;
    HANDLE h = CreateFileW(path(name, p), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = WriteFile(h, buf, n, &put, NULL) && put == n && FlushFileBuffers(h);
    return CloseHandle(h) && ok;
}

bool storage_exists(const char *name)
{
    WCHAR p[MAX_PATH];
    return GetFileAttributesW(path(name, p)) != INVALID_FILE_ATTRIBUTES;
}

bool storage_rename(const char *from, const char *to)
{
    WCHAR a[MAX_PATH], b[MAX_PATH];
    return MoveFileExW(path(from, a), path(to, b), MOVEFILE_WRITE_THROUGH) != 0;
}

bool storage_remove(const char *name)
{
    WCHAR p[MAX_PATH];
    return DeleteFileW(path(name, p)) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

uint32_t storage_free_mb(void)
{
    ULARGE_INTEGER n;
    return GetDiskFreeSpaceExW(root, &n, NULL, NULL) ? (uint32_t)(n.QuadPart >> 20) : 0u;
}
