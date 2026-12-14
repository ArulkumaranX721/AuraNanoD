
#include <stdio.h>

#include "Database.h"
#include "storage.h"
#include "RecordManager.h"
#include "PageManager.h"
#include "RecoveryManager.h"
#include "BufferPool.h"
#include "TableManager.h"
#include "TableRecordManager.h"
#include "SQL6.h"
#include "UserManager.h"
#include "LanServer.h"


void command_loop(DatabaseConfig *database);

int main(void)
{
    DatabaseConfig database = {0};
    int server_started = 0;

    printf("========================================\n");
    printf("        LuraXDB DATABASE ENGINE\n");
    printf("========================================\n");

    printf("Project Status : STARTING\n");
    printf("Language       : C17\n");
    printf("Module         : CORE ENGINE\n");

    database_configure(&database);

    printf("\nDatabase configuration loaded.\n");

    if (!storage_initialize(&database))
    {
        printf("\nLuraXDB could not initialize storage.\n");
        return 1;
    }

    if (!recovery_manager_initialize(database.storage_path))
    {
        printf("\nLuraXDB could not initialize Recovery Manager.\n");
        return 1;
    }

    if (!recovery_manager_recover())
    {
        printf("\nRecovery failed. Startup stopped safely.\n");
        return 1;
    }

    if (!page_manager_initialize(database.storage_path))
    {
        printf("\nPage Manager initialization failed.\n");
        return 1;
    }

    if (!buffer_pool_initialize())
    {
        printf("\nBuffer Pool initialization failed.\n");
        return 1;
    }

    if (!table_manager_initialize())
    {
        printf("\nTable Manager initialization failed.\n");
        return 1;
    }

    if (!sql6_initialize())
    {
        printf("\nSQL6 initialization failed.\n");
        return 1;
    }

    if (!table_record_manager_initialize())
    {
        printf("\nTable Record Manager initialization failed.\n");
        return 1;
    }

    if (!record_manager_initialize())
    {
        printf("\nRecord Manager initialization failed.\n");
        return 1;
    }

    /*
     * Sprint 19:
     * Load users and authenticate the local administrator/user.
     */
    if (!user_manager_startup(database.storage_path))
    {
        printf("\nAuthentication failed. Database access denied.\n");
        return 1;
    }

    printf("\nAuthenticated user: %s\n",
           user_manager_current_username());

    /*
     * Sprint 21:
     * Start LAN TCP listener on port 5050.
     */
    server_started = lan_server_start(5050);
    

    if (!server_started)
    {
        printf("\nWarning: LAN server could not start.\n");
        printf("Local database CLI is still available.\n");
    }

    command_loop(&database);

    if (server_started)
    {
        lan_server_stop();
    }

    printf("\nLuraXDB has been shut down.\n");

    return 0;
}
