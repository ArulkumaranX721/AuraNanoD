#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "PageManager.h"
#include "RecoveryManager.h"

#define TEST_TEXT "LuraXDB Sprint 13A committed page recovery test"

static int initialize_engine(const char *directory)
{
    if (!recovery_manager_initialize(directory)) return 0;
    if (!recovery_manager_recover()) return 0;
    if (!page_manager_initialize(directory)) return 0;
    return 1;
}

static int run_normal_write(const char *directory)
{
    char output[128];
    unsigned char raw_page[PAGE_SIZE] = {0};
    unsigned char raw_read[PAGE_SIZE];
    if (!initialize_engine(directory)) return 0;
    if (!page_manager_write_text(0, TEST_TEXT)) return 0;
    memset(output, 0, sizeof(output));
    if (!page_manager_read_text(0, output, (int)sizeof(output))) return 0;
    if (strcmp(output, TEST_TEXT) != 0) return 0;
    memcpy(raw_page, "LuraXDB raw page WAL test", 26);
    if (!page_manager_write_page(1, raw_page, sizeof(raw_page))) return 0;
    if (!page_manager_read_page(1, raw_read, sizeof(raw_read))) return 0;
    if (memcmp(raw_page, raw_read, PAGE_SIZE) != 0) return 0;
    printf("NORMAL TEXT AND RAW WAL WRITE TESTS: PASS\n");
    return 1;
}

/* Simulate a crash after the WAL COMMIT is durable but before pages.dat is updated. */
static int run_crash_write(const char *directory)
{
    unsigned char page[PAGE_SIZE] = {0};
    uint64_t transaction_id;
    if (!initialize_engine(directory)) return 0;
    memcpy(page, TEST_TEXT, sizeof(TEST_TEXT));
    if (!recovery_manager_begin(&transaction_id)) return 0;
    if (!recovery_manager_log_page_write(transaction_id, 0, page))
    {
        recovery_manager_abort(transaction_id);
        return 0;
    }
    if (!recovery_manager_commit(transaction_id)) return 0;
    printf("CRASH SIMULATION: WAL COMMIT is durable; data page was not written.\n");
    return 1;
}

static int run_crash_verify(const char *directory)
{
    unsigned char page[PAGE_SIZE];
    char output[128];
    if (!recovery_manager_initialize(directory)) return 0;
    if (!recovery_manager_recover()) return 0;
    if (!page_manager_initialize(directory)) return 0;
    if (page_manager_get_page_count() != 1) return 0;
    if (!page_manager_read_page(0, page, sizeof(page))) return 0;
    memset(output, 0, sizeof(output));
    memcpy(output, page, sizeof(output) - 1u);
    if (strcmp(output, TEST_TEXT) != 0) return 0;
    printf("RESTART RECOVERY TEST: PASS\n");
    return 1;
}

int main(int argc, char **argv)
{
    int ok = 0;
    if (argc != 3)
    {
        printf("Usage: Sprint13AIntegrationTest.exe <normal|crash-write|crash-verify> <storage-directory>\n");
        return 2;
    }

    if (strcmp(argv[1], "normal") == 0) ok = run_normal_write(argv[2]);
    else if (strcmp(argv[1], "crash-write") == 0) ok = run_crash_write(argv[2]);
    else if (strcmp(argv[1], "crash-verify") == 0) ok = run_crash_verify(argv[2]);
    else
    {
        printf("Unknown test mode: %s\n", argv[1]);
        return 2;
    }

    if (!ok)
    {
        printf("SPRINT 13A INTEGRATION TEST: FAIL\n");
        return 1;
    }
    return 0;
}
