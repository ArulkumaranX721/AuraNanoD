#ifndef LURAXDB_RECOVERY_MANAGER_H
#define LURAXDB_RECOVERY_MANAGER_H

#include <stdint.h>
#include "PageManager.h"

/* Sprint 13 write-ahead log (WAL) foundation.
   A page image is replayed only when its transaction has a durable COMMIT record. */
int recovery_manager_initialize(const char *storage_directory);
int recovery_manager_begin(uint64_t *transaction_id);
int recovery_manager_log_page_write(uint64_t transaction_id,
                                    uint32_t page_id,
                                    const unsigned char page[PAGE_SIZE]);
int recovery_manager_commit(uint64_t transaction_id);
int recovery_manager_abort(uint64_t transaction_id);
int recovery_manager_recover(void);
void recovery_manager_show_info(void);

#endif
