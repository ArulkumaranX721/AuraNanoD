#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif
#include "RecoveryManager.h"

#define WAL_PATH_SIZE 512
#define WAL_MAGIC "LXW1"
#define WAL_VERSION 1u
#define WAL_PAGE_IMAGE 1u
#define WAL_COMMIT 2u

#pragma pack(push, 1)
typedef struct
{
    char magic[4];
    uint16_t version;
    uint16_t type;
    uint64_t transaction_id;
    uint32_t page_id;
    uint32_t payload_size;
    uint32_t checksum;
} WalHeader;
#pragma pack(pop)

typedef struct
{
    uint64_t *items;
    size_t count;
    size_t capacity;
} TransactionIds;

static char wal_path[WAL_PATH_SIZE];
static char pages_path[WAL_PATH_SIZE];
static uint64_t next_transaction_id = 1;
static uint64_t active_transaction_id = 0;
static int initialized = 0;
static unsigned long long records_written = 0;
static unsigned long long pages_replayed = 0;
static TransactionIds committed_transactions = {0};

static uint32_t checksum_bytes(const unsigned char *data, size_t length)
{
    uint32_t hash = 2166136261u;
    size_t i;
    for (i = 0; i < length; ++i)
    {
        hash ^= data[i];
        hash *= 16777619u;
    }
    return hash;
}

static int sync_file(FILE *file)
{
    if (fflush(file) != 0) return 0;
#ifdef _WIN32
    return _commit(_fileno(file)) == 0;
#else
    return fsync(fileno(file)) == 0;
#endif
}

static int id_contains(const TransactionIds *ids, uint64_t value)
{
    size_t i;
    for (i = 0; i < ids->count; ++i)
        if (ids->items[i] == value) return 1;
    return 0;
}

static int id_add(TransactionIds *ids, uint64_t value)
{
    uint64_t *grown;
    size_t capacity;
    if (id_contains(ids, value)) return 1;
    if (ids->count == ids->capacity)
    {
        capacity = ids->capacity ? ids->capacity * 2u : 16u;
        if (capacity < ids->capacity || capacity > SIZE_MAX / sizeof(*grown)) return 0;
        grown = (uint64_t *)realloc(ids->items, capacity * sizeof(*grown));
        if (grown == NULL) return 0;
        ids->items = grown;
        ids->capacity = capacity;
    }
    ids->items[ids->count++] = value;
    return 1;
}

/* Scan the WAL and repair only an incomplete/corrupt trailing record. */
static int scan_commits(TransactionIds *committed, uint64_t *max_id)
{
    FILE *file = fopen(wal_path, "rb");
    WalHeader header;
    long valid_end = 0;
    int damaged_tail = 0;
    if (file == NULL) return 1; /* A new database has no WAL yet. */

    for (;;)
    {
        size_t got = fread(&header, 1, sizeof(header), file);
        unsigned char *payload = NULL;
        if (got == 0)
        {
            if (feof(file)) break;
            fclose(file);
            return 0;
        }
        if (got != sizeof(header) || memcmp(header.magic, WAL_MAGIC, 4) != 0 ||
            header.version != WAL_VERSION || header.transaction_id == 0)
        {
            damaged_tail = 1;
            break;
        }
        if (header.transaction_id > *max_id) *max_id = header.transaction_id;
        if (header.type == WAL_PAGE_IMAGE && header.payload_size == PAGE_SIZE)
        {
            payload = (unsigned char *)malloc(PAGE_SIZE);
            if (payload == NULL) { fclose(file); return 0; }
            if (fread(payload, 1, PAGE_SIZE, file) != PAGE_SIZE ||
                checksum_bytes(payload, PAGE_SIZE) != header.checksum)
            {
                free(payload);
                damaged_tail = 1;
                break;
            }
            free(payload);
        }
        else if (header.type == WAL_COMMIT && header.payload_size == 0 && header.checksum == 0)
        {
            if (!id_add(committed, header.transaction_id)) { fclose(file); return 0; }
        }
        else
        {
            damaged_tail = 1;
            break;
        }
        valid_end = ftell(file);
        if (valid_end < 0) { fclose(file); return 0; }
    }
    fclose(file);

    if (damaged_tail)
    {
        FILE *repair = fopen(wal_path, "r+b");
        int result = 0;
        if (repair == NULL || fseek(repair, valid_end, SEEK_SET) != 0)
        {
            if (repair != NULL) fclose(repair);
            return 0;
        }
#ifdef _WIN32
        result = _chsize_s(_fileno(repair), (long long)valid_end) == 0;
#else
        result = ftruncate(fileno(repair), (off_t)valid_end) == 0;
#endif
        if (fclose(repair) != 0) result = 0;
        if (!result) return 0;
        printf("WAL: discarded an incomplete trailing record.\n");
    }
    return 1;
}

int recovery_manager_initialize(const char *storage_directory)
{
    int a, b;
    TransactionIds committed = {0};
    uint64_t max_id = 0;
    if (storage_directory == NULL || storage_directory[0] == '\0') return 0;
    a = snprintf(wal_path, sizeof(wal_path), "%s/luraxdb.wal", storage_directory);
    b = snprintf(pages_path, sizeof(pages_path), "%s/pages.dat", storage_directory);
    if (a < 0 || (size_t)a >= sizeof(wal_path) || b < 0 || (size_t)b >= sizeof(pages_path))
        return 0;
    if (!scan_commits(&committed, &max_id))
    {
        free(committed.items);
        printf("Recovery Manager: WAL scan failed.\n");
        return 0;
    }
    free(committed_transactions.items);
    committed_transactions = committed;
    if (max_id == UINT64_MAX)
    {
        free(committed_transactions.items);
        committed_transactions.items = NULL;
        committed_transactions.count = 0;
        committed_transactions.capacity = 0;
        return 0;
    }
    next_transaction_id = max_id + 1u;
    active_transaction_id = 0;
    initialized = 1;
    printf("Recovery Manager initialized. Next transaction ID: %llu\n",
           (unsigned long long)next_transaction_id);
    return 1;
}

static int append_record(const WalHeader *header, const unsigned char *payload)
{
    FILE *file;
    int ok;
    if (!initialized) return 0;
    file = fopen(wal_path, "ab");
    if (file == NULL) return 0;
    ok = fwrite(header, 1, sizeof(*header), file) == sizeof(*header);
    if (ok && header->payload_size != 0)
        ok = payload != NULL && fwrite(payload, 1, header->payload_size, file) == header->payload_size;
    if (ok) ok = sync_file(file);
    if (fclose(file) != 0) ok = 0;
    if (ok) records_written++;
    return ok;
}

int recovery_manager_begin(uint64_t *transaction_id)
{
    if (!initialized || transaction_id == NULL || next_transaction_id == UINT64_MAX) return 0;
    if (active_transaction_id != 0) return 0;
    *transaction_id = next_transaction_id++;
    active_transaction_id = *transaction_id;
    return 1;
}

int recovery_manager_log_page_write(uint64_t transaction_id, uint32_t page_id,
                                    const unsigned char page[PAGE_SIZE])
{
    WalHeader header;
    if (!initialized || transaction_id == 0 || page == NULL ||
        transaction_id != active_transaction_id ||
        id_contains(&committed_transactions, transaction_id)) return 0;
    memset(&header, 0, sizeof(header));
    memcpy(header.magic, WAL_MAGIC, 4);
    header.version = WAL_VERSION;
    header.type = WAL_PAGE_IMAGE;
    header.transaction_id = transaction_id;
    header.page_id = page_id;
    header.payload_size = PAGE_SIZE;
    header.checksum = checksum_bytes(page, PAGE_SIZE);
    return append_record(&header, page);
}

int recovery_manager_commit(uint64_t transaction_id)
{
    WalHeader header;
    if (!initialized || transaction_id == 0 ||
        transaction_id != active_transaction_id) return 0;
    memset(&header, 0, sizeof(header));
    memcpy(header.magic, WAL_MAGIC, 4);
    header.version = WAL_VERSION;
    header.type = WAL_COMMIT;
    header.transaction_id = transaction_id;
    if (!append_record(&header, NULL))
    {
        active_transaction_id = 0;
        return 0;
    }
    active_transaction_id = 0;
    return id_add(&committed_transactions, transaction_id);
}

int recovery_manager_abort(uint64_t transaction_id)
{
    if (!initialized || transaction_id == 0 ||
        transaction_id != active_transaction_id) return 0;
    /* An uncommitted page image is ignored during recovery. */
    active_transaction_id = 0;
    return 1;
}

int recovery_manager_recover(void)
{
    TransactionIds committed = {0};
    uint64_t max_id = 0;
    FILE *wal;
    WalHeader header;
    FILE *pages = NULL;
    unsigned char *payload = NULL;
    int ok = 1;
    if (!initialized || !scan_commits(&committed, &max_id)) return 0;
    pages_replayed = 0;
    wal = fopen(wal_path, "rb");
    if (wal == NULL) { free(committed.items); return 1; }
    payload = (unsigned char *)malloc(PAGE_SIZE);
    if (payload == NULL) { fclose(wal); free(committed.items); return 0; }
    while (fread(&header, 1, sizeof(header), wal) == sizeof(header))
    {
        if (header.type == WAL_PAGE_IMAGE)
        {
            if (fread(payload, 1, PAGE_SIZE, wal) != PAGE_SIZE ||
                checksum_bytes(payload, PAGE_SIZE) != header.checksum) { ok = 0; break; }
            if (id_contains(&committed, header.transaction_id))
            {
                long offset;
#if LONG_MAX < 4294967295LL
                if (header.page_id > (uint32_t)(LONG_MAX / PAGE_SIZE)) { ok = 0; break; }
#endif
                offset = (long)header.page_id * PAGE_SIZE;
                if (pages == NULL)
                {
                    pages = fopen(pages_path, "r+b");
                    if (pages == NULL) pages = fopen(pages_path, "w+b");
                }
                if (pages == NULL || fseek(pages, offset, SEEK_SET) != 0 ||
                    fwrite(payload, 1, PAGE_SIZE, pages) != PAGE_SIZE || fflush(pages) != 0)
                { ok = 0; break; }
                pages_replayed++;
            }
        }
    }
    if (pages != NULL)
    {
        if (sync_file(pages) == 0) ok = 0;
        if (fclose(pages) != 0) ok = 0;
    }
    if (fclose(wal) != 0) ok = 0;
    free(payload);
    free(committed.items);
    if (ok) printf("Recovery complete. Committed page images replayed: %llu\n", pages_replayed);
    else printf("Recovery failed while replaying the WAL.\n");
    return ok;
}

void recovery_manager_show_info(void)
{
    printf("\nLuraXDB Recovery Manager\n");
    printf("------------------------\n");
    printf("WAL File          : %s\n", initialized ? wal_path : "Not initialized");
    printf("Records Written   : %llu\n", records_written);
    printf("Page Images Replayed: %llu\n", pages_replayed);
    printf("Next Transaction  : %llu\n", (unsigned long long)next_transaction_id);
}
