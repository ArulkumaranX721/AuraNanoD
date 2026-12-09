#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include "PageManager.h"
#include "StorageIntegrity.h"

#define INTEGRITY_PATH_SIZE 512

static int make_path(char *output, size_t capacity, const char *directory, const char *name)
{
    int written = snprintf(output, capacity, "%s/%s", directory, name);
    return written >= 0 && (size_t)written < capacity;
}

static int file_size(const char *path, uint64_t *size)
{
    struct stat info;
    if (stat(path, &info) != 0 || info.st_size < 0) return 0;
    *size = (uint64_t)info.st_size;
    return 1;
}

static int check_metadata(const char *path)
{
    FILE *file = fopen(path, "rb");
    char signature[16] = {0};
    size_t count;
    if (file == NULL) return 0;
    count = fread(signature, 1, sizeof(signature) - 1u, file);
    fclose(file);
    (void)count;
    return strncmp(signature, "LURAXDB\n", 8) == 0;
}

int storage_integrity_check(const char *storage_directory, StorageIntegrityReport *report)
{
    char path[INTEGRITY_PATH_SIZE];
    uint64_t bytes = 0;
    if (storage_directory == NULL || report == NULL) return 0;
    memset(report, 0, sizeof(*report));

    if (!make_path(path, sizeof(path), storage_directory, "luraxdb.meta")) return 0;
    report->metadata_ok = check_metadata(path);

    if (!make_path(path, sizeof(path), storage_directory, "pages.dat")) return 0;
    report->pages_file_present = file_size(path, &bytes);
    if (report->pages_file_present)
    {
        report->pages_file_bytes = bytes;
        report->pages_alignment_ok = (bytes % PAGE_SIZE) == 0;
        if (report->pages_alignment_ok) report->page_count = bytes / PAGE_SIZE;
    }

    if (!make_path(path, sizeof(path), storage_directory, "luraxdb.wal")) return 0;
    report->wal_file_present = file_size(path, &bytes);
    if (report->wal_file_present) report->wal_file_bytes = bytes;

    report->overall_ok = report->metadata_ok && report->pages_file_present &&
                         report->pages_alignment_ok;
    return report->overall_ok;
}

void storage_integrity_print(const StorageIntegrityReport *report)
{
    if (report == NULL) return;
    printf("\nLuraXDB Storage Integrity Report\n");
    printf("-------------------------------\n");
    printf("Metadata signature : %s\n", report->metadata_ok ? "VALID" : "INVALID / MISSING");
    printf("pages.dat           : %s\n", report->pages_file_present ? "PRESENT" : "NOT FOUND");
    if (report->pages_file_present)
    {
        printf("Page file size      : %llu bytes\n", (unsigned long long)report->pages_file_bytes);
        printf("Page alignment      : %s\n", report->pages_alignment_ok ? "VALID" : "INVALID");
        printf("Pages detected      : %llu\n", (unsigned long long)report->page_count);
    }
    printf("WAL file             : %s\n", report->wal_file_present ? "PRESENT" : "NOT CREATED");
    if (report->wal_file_present)
        printf("WAL size             : %llu bytes\n", (unsigned long long)report->wal_file_bytes);
    printf("Overall result       : %s\n", report->overall_ok ? "PASS" : "FAIL");
}
