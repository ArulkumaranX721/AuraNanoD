#ifndef LURAXDB_STORAGE_INTEGRITY_H
#define LURAXDB_STORAGE_INTEGRITY_H

#include <stdint.h>

typedef struct
{
    int metadata_ok;
    int pages_file_present;
    int pages_alignment_ok;
    uint64_t page_count;
    uint64_t pages_file_bytes;
    int wal_file_present;
    uint64_t wal_file_bytes;
    int overall_ok;
} StorageIntegrityReport;

/* Checks metadata signature and fixed-size page-file alignment without modifying data. */
int storage_integrity_check(const char *storage_directory,
                            StorageIntegrityReport *report);
void storage_integrity_print(const StorageIntegrityReport *report);

#endif
