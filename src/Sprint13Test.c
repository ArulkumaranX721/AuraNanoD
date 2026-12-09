#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <unistd.h>
#endif
#include "RecoveryManager.h"
#include "StorageIntegrity.h"

static int make_test_directory(void)
{
#ifdef _WIN32
    if (_mkdir("sprint13_test_data") == 0) return 1;
#else
    if (mkdir("sprint13_test_data", 0775) == 0) return 1;
#endif
    return errno == EEXIST;
}

int main(void)
{
    unsigned char committed_page[PAGE_SIZE];
    unsigned char uncommitted_page[PAGE_SIZE];
    unsigned char read_back[PAGE_SIZE];
    uint64_t committed_tx, uncommitted_tx;
    FILE *pages;
    StorageIntegrityReport report;
    size_t i;

    if (!make_test_directory()) { puts("FAIL: cannot create test directory"); return 1; }
    pages = fopen("sprint13_test_data/pages.dat", "wb");
    if (pages == NULL) { puts("FAIL: cannot create pages.dat"); return 1; }
    fclose(pages);

    for (i = 0; i < PAGE_SIZE; ++i)
    {
        committed_page[i] = (unsigned char)(i % 251u);
        uncommitted_page[i] = (unsigned char)(255u - (i % 251u));
    }

    if (!recovery_manager_initialize("sprint13_test_data")) return 1;
    if (!recovery_manager_begin(&committed_tx) ||
        !recovery_manager_log_page_write(committed_tx, 0, committed_page) ||
        !recovery_manager_commit(committed_tx))
    { puts("FAIL: committed WAL transaction"); return 1; }

    if (!recovery_manager_begin(&uncommitted_tx) ||
        !recovery_manager_log_page_write(uncommitted_tx, 1, uncommitted_page))
    { puts("FAIL: uncommitted WAL transaction"); return 1; }

    if (!recovery_manager_recover()) return 1;
    pages = fopen("sprint13_test_data/pages.dat", "rb");
    if (pages == NULL || fread(read_back, 1, PAGE_SIZE, pages) != PAGE_SIZE)
    { if (pages) fclose(pages); puts("FAIL: read recovered page"); return 1; }
    fclose(pages);
    if (memcmp(read_back, committed_page, PAGE_SIZE) != 0)
    { puts("FAIL: committed page image mismatch"); return 1; }

    pages = fopen("sprint13_test_data/pages.dat", "rb");
    if (pages == NULL || fseek(pages, 0, SEEK_END) != 0 || ftell(pages) != PAGE_SIZE)
    { if (pages) fclose(pages); puts("FAIL: uncommitted page was replayed"); return 1; }
    fclose(pages);

    /* Supply the metadata signature expected by the integrity checker. */
    pages = fopen("sprint13_test_data/luraxdb.meta", "wb");
    if (pages == NULL) return 1;
    fputs("LURAXDB\nNAME=Sprint13Test\nVERSION=1\n", pages);
    fclose(pages);

    if (!storage_integrity_check("sprint13_test_data", &report))
    { storage_integrity_print(&report); puts("FAIL: integrity check"); return 1; }
    storage_integrity_print(&report);
    puts("SPRINT 13 TESTS: PASS");
    puts("Test data is isolated in ./sprint13_test_data");
    return 0;
}
