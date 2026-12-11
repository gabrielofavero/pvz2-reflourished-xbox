/* Android external storage for the guest startup probe. SPDX-License-Identifier: MIT */
#ifndef GUEST_STORAGE_H
#define GUEST_STORAGE_H

/* Bionic LP64 statfs and statfs64 use the same layout. */
typedef struct {
    int64_t type, block_size, blocks, blocks_free, blocks_available, files, files_free;
    int32_t fsid[2];
    int64_t name_max, fragment_size, flags, reserved[4];
} startup_statfs;

static int startup_storage_error(DWORD error)
{
    switch (error) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND: return 2; /* ENOENT */
    case ERROR_ACCESS_DENIED: return 13; /* EACCES */
    case ERROR_DIRECTORY: return 20; /* ENOTDIR */
    case ERROR_INVALID_NAME: return 22; /* EINVAL */
    case ERROR_FILENAME_EXCED_RANGE: return 36; /* ENAMETOOLONG */
    default: return 5; /* EIO */
    }
}

/* /sdcard is rooted in the host's application data directory. Accept Android
 * separators and keep guest components from being interpreted as Windows paths. */
static int startup_storage_path(const wchar_t *root, const char *path, wchar_t out[MAX_PATH])
{
    const char prefix[] = "/sdcard";
    if (strncmp(path, prefix, sizeof prefix - 1)) return 2; /* ENOENT */
    path += sizeof prefix - 1;
    if (*path && *path != '/') return 2;
    if (!root || !*root) return 2;

    size_t size = wcslen(root);
    if (size >= MAX_PATH) return 36;
    memcpy(out, root, (size + 1) * sizeof *out);
    while (*path) {
        if (*path == '/') {
            ++path;
            continue;
        }
        const size_t length = strcspn(path, "/");
        const char last = path[length - 1];
        if (length == 1 && last == '.') {
            ++path;
            continue;
        }
        if (last == '.' || last == ' ' || strcspn(path, "/\\:<>\"|?*") != length)
            return 22; /* EINVAL */
        if (length >= MAX_PATH || size + 2 >= MAX_PATH) return 36;
        if (out[size - 1] != L'\\') out[size++] = L'\\';
        const int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, (int)length,
                                              out + size, (int)(MAX_PATH - size - 1));
        if (!chars) return GetLastError() == ERROR_INSUFFICIENT_BUFFER ? 36 : 84; /* EILSEQ */
        size += chars;
        out[size] = L'\0';
        path += length;
    }
    return 0;
}

static int startup_disk_stats(const wchar_t *root, const char *path, startup_statfs *out)
{
    wchar_t host_path[MAX_PATH];
    const int error = startup_storage_path(root, path, host_path);
    if (error) return error;

    WIN32_FILE_ATTRIBUTE_DATA info;
    if (!GetFileAttributesExW(host_path, GetFileExInfoStandard, &info))
        return startup_storage_error(GetLastError());
    if (!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        if (path[strlen(path) - 1] == '/') return 20; /* ENOTDIR */
        wchar_t *slash = wcsrchr(host_path, L'\\');
        if (!slash) return 20;
        slash[1] = L'\0';
    }

    ULARGE_INTEGER available, total, free_bytes;
    if (!GetDiskFreeSpaceExW(host_path, &available, &total, &free_bytes))
        return startup_storage_error(GetLastError());

    /* Report capacity in fixed 4 KiB units, as the desktop driver does. */
    const int block_size = 4096;
    memset(out, 0, sizeof *out);
    out->block_size = out->fragment_size = block_size;
    out->blocks = total.QuadPart / block_size;
    out->blocks_free = free_bytes.QuadPart / block_size;
    out->blocks_available = available.QuadPart / block_size;
    out->name_max = 255;
    return 0;
}

#endif /* GUEST_STORAGE_H */
