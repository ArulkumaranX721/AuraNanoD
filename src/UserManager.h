#ifndef LURAXDB_USER_MANAGER_H
#define LURAXDB_USER_MANAGER_H

int user_manager_startup(const char *storage_directory);
int user_manager_is_admin(void);
const char *user_manager_current_username(void);
int user_manager_execute_command(const char *command);

int user_manager_authenticate_remote(
    const char *username,
    const char *password
);

#endif