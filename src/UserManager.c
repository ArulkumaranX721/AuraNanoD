#define _CRT_SECURE_NO_WARNINGS
#include "UserManager.h"

#include <windows.h>
#include <bcrypt.h>
#include <conio.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>

#define UM_MAX_USERS 128
#define UM_NAME 33
#define UM_SALT 16
#define UM_HASH 32
#define UM_ROUNDS 210000u
#define UM_ADMIN 2u
#define UM_USER 1u
#define UM_MIN_PASSWORD 10

typedef struct {
    char magic[8];
    uint32_t version;
    uint32_t count;         
} UM_Header;

typedef struct {
    char name[UM_NAME];
    unsigned char salt[UM_SALT];
    unsigned char hash[UM_HASH];
    uint32_t rounds;
    uint32_t role;
    uint32_t enabled;
} UM_Record;

static UM_Record users[UM_MAX_USERS];
static uint32_t user_count;
static char user_path[MAX_PATH];
static char current_user[UM_NAME];
static uint32_t current_role;

static int same(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        ++a; ++b;
    }
    return *a == *b;
}

static void wipe(void *p, size_t n) {
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n--) *v++ = 0;
}

static int valid_name(const char *s) {
    size_t n = strlen(s), i;
    if (n < 3 || n >= UM_NAME) return 0;
    for (i = 0; i < n; ++i)
        if (!(isalnum((unsigned char)s[i]) || s[i] == '_' || s[i] == '-'))
            return 0;
    return 1;
}

static int find_user(const char *name) {
    uint32_t i;
    for (i = 0; i < user_count; ++i)
        if (same(users[i].name, name)) return (int)i;
    return -1;
}

static int read_secret(const char *prompt, char *out, size_t cap) {
    size_t n = 0;
    int ch;
    printf("%s", prompt); fflush(stdout);
    for (;;) {
        ch = _getch();
        if (ch == '\r' || ch == '\n') { putchar('\n'); break; }
        if (ch == 3) { putchar('\n'); wipe(out, cap); return 0; }
        if (ch == '\b') {
            if (n) { --n; out[n] = 0; printf("\b \b"); fflush(stdout); }
            continue;
        }
        if (ch == 0 || ch == 224) { (void)_getch(); continue; }
        if (ch >= 32 && ch <= 126 && n + 1 < cap) {
            out[n++] = (char)ch; putchar('*'); fflush(stdout);
        }
    }
    out[n] = 0;
    return 1;
}

static int hash_password(const char *password,
                         const unsigned char salt[UM_SALT],
                         uint32_t rounds, unsigned char out[UM_HASH]) {
    BCRYPT_ALG_HANDLE alg = NULL;
    NTSTATUS st = BCryptOpenAlgorithmProvider(
        &alg, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (st < 0) return 0;
    st = BCryptDeriveKeyPBKDF2(alg, (PUCHAR)password,
        (ULONG)strlen(password), (PUCHAR)salt, UM_SALT,
        (ULONGLONG)rounds, out, UM_HASH, 0);
    BCryptCloseAlgorithmProvider(alg, 0);
    return st >= 0;
}

static int save_users(void) {
    char temp[MAX_PATH];
    FILE *f;
    UM_Header hd;
    if (snprintf(temp, sizeof(temp), "%s.tmp", user_path) >= (int)sizeof(temp))
        return 0;
    memset(&hd, 0, sizeof(hd));
    memcpy(hd.magic, "LUXUSR19", 8);
    hd.version = 1;
    hd.count = user_count;
    f = fopen(temp, "wb");
    if (!f) return 0;
    if (fwrite(&hd, sizeof(hd), 1, f) != 1 ||
        (user_count && fwrite(users, sizeof(users[0]), user_count, f) != user_count) ||
        fflush(f) != 0) {
        fclose(f); DeleteFileA(temp); return 0;
    }
    if (fclose(f) != 0) { DeleteFileA(temp); return 0; }
    if (!MoveFileExA(temp, user_path,
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileA(temp); return 0;
    }
    return 1;
}

static int load_users(void) {
    FILE *f;
    UM_Header hd;
    long size, expected;
    DWORD attr = GetFileAttributesA(user_path);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND ||
            GetLastError() == ERROR_PATH_NOT_FOUND) return 1;
        return 0;
    }
    f = fopen(user_path, "rb");
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < (long)sizeof(hd) ||
        fseek(f, 0, SEEK_SET) != 0 || fread(&hd, sizeof(hd), 1, f) != 1) {
        fclose(f); return 0;
    }
    expected = (long)sizeof(hd) + (long)hd.count * (long)sizeof(users[0]);
    if (memcmp(hd.magic, "LUXUSR19", 8) || hd.version != 1 ||
        hd.count > UM_MAX_USERS || size != expected) {
        fclose(f); printf("User store is corrupt or unsupported.\n"); return 0;
    }
    if (hd.count && fread(users, sizeof(users[0]), hd.count, f) != hd.count) {
        fclose(f); return 0;
    }
    fclose(f);
    user_count = hd.count;
    return 1;
}

static int create_record(const char *name, const char *password, uint32_t role) {
    UM_Record r;
    if (!valid_name(name)) {
        printf("Username must be 3-32 characters: letters, numbers, _ or -.\n");
        return 0;
    }
    if (strlen(password) < UM_MIN_PASSWORD) {
        printf("Password must contain at least %d characters.\n", UM_MIN_PASSWORD);
        return 0;
    }
    if (find_user(name) >= 0) { printf("User already exists.\n"); return 0; }
    if (user_count >= UM_MAX_USERS) { printf("User limit reached.\n"); return 0; }

    memset(&r, 0, sizeof(r));
    strcpy(r.name, name);
    if (BCryptGenRandom(NULL, r.salt, UM_SALT, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0 ||
        !hash_password(password, r.salt, UM_ROUNDS, r.hash)) {
        wipe(&r, sizeof(r)); printf("Secure password setup failed.\n"); return 0;
    }
    r.rounds = UM_ROUNDS; r.role = role; r.enabled = 1;
    users[user_count++] = r;
    if (!save_users()) {
        --user_count; wipe(&users[user_count], sizeof(users[0]));
        wipe(&r, sizeof(r)); printf("Could not save users.dat.\n"); return 0;
    }
    wipe(&r, sizeof(r));
    printf("User created: %s\n", name);
    return 1;
}

static int prompt_create(const char *name, uint32_t role) {
    char p1[256] = {0}, p2[256] = {0};
    int ok = 0;
    if (read_secret("New password: ", p1, sizeof(p1)) &&
        read_secret("Confirm password: ", p2, sizeof(p2))) {
        if (strcmp(p1, p2)) printf("Passwords do not match.\n");
        else ok = create_record(name, p1, role);
    }
    wipe(p1, sizeof(p1)); wipe(p2, sizeof(p2));
    return ok;
}

static int authenticate(const char *name, const char *password) {
    unsigned char candidate[UM_HASH];
    int i = find_user(name), ok = 0;
    if (i < 0 || !users[i].enabled) return 0;
    if (hash_password(password, users[i].salt, users[i].rounds, candidate)) {
        size_t j; unsigned char diff = 0;
        for (j = 0; j < UM_HASH; ++j) diff |= candidate[j] ^ users[i].hash[j];
        ok = (diff == 0);
    }
    wipe(candidate, sizeof(candidate));
    return ok;
}
int user_manager_authenticate_remote(
    const char *username,
    const char *password)
{
    if (username == NULL || password == NULL)
        return 0;

    if (username[0] == '\0' || password[0] == '\0')
        return 0;

    return authenticate(username, password);
}

static int login(void) {
    char name[UM_NAME], pass[256];
    int tries;
    for (tries = 0; tries < 3; ++tries) {
        printf("\nLuraXDB Login (%d/3)\nUsername: ", tries + 1);
        if (!fgets(name, sizeof(name), stdin)) return 0;
        name[strcspn(name, "\r\n")] = 0;
        memset(pass, 0, sizeof(pass));
        if (!read_secret("Password: ", pass, sizeof(pass))) return 0;
        if (authenticate(name, pass)) {
            int i = find_user(name);
            strcpy(current_user, users[i].name);
            current_role = users[i].role;
            wipe(pass, sizeof(pass));
            printf("Login successful. Welcome, %s.\n", current_user);
            return 1;
        }
        wipe(pass, sizeof(pass));
        printf("Invalid credentials or disabled account.\n");
        Sleep(700);
    }
    return 0;
}

int user_manager_startup(const char *directory) {
    char admin[UM_NAME];
    DWORD attr;
    if (!directory || !*directory) return 0;
    attr = GetFileAttributesA(directory);
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        printf("Storage directory not found: %s\n", directory); return 0;
    }
    if (snprintf(user_path, sizeof(user_path), "%s\\users.dat", directory)
        >= (int)sizeof(user_path)) return 0;
    if (!load_users()) return 0;
    if (user_count == 0) {
        printf("\nFirst startup: create the initial administrator.\nUsername: ");
        if (!fgets(admin, sizeof(admin), stdin)) return 0;
        admin[strcspn(admin, "\r\n")] = 0;
        if (!prompt_create(admin, UM_ADMIN)) return 0;
    }
    return login();
}

int user_manager_is_admin(void) { return current_role == UM_ADMIN; }
const char *user_manager_current_username(void) { return current_user; }

static int require_admin(void) {
    if (!user_manager_is_admin()) {
        printf("Permission denied: administrator account required.\n");
        return 0;
    }
    return 1;
}

static void list_users(void) {
    uint32_t i;
    if (!require_admin()) return;
    printf("\n%-20s %-10s %-10s\n", "USERNAME", "ROLE", "STATUS");
    for (i = 0; i < user_count; ++i)
        printf("%-20s %-10s %-10s\n", users[i].name,
            users[i].role == UM_ADMIN ? "ADMIN" : "USER",
            users[i].enabled ? "ENABLED" : "DISABLED");
}

static int set_enabled(const char *name, uint32_t enabled) {
    int i = find_user(name);
    UM_Record old;
    uint32_t n = 0, k;
    if (!require_admin()) return 0;
    if (i < 0) { printf("User not found.\n"); return 0; }
    if (!enabled && users[i].role == UM_ADMIN) {
        for (k = 0; k < user_count; ++k)
            if (users[k].role == UM_ADMIN && users[k].enabled) ++n;
        if (n <= 1) { printf("Cannot disable the last active administrator.\n"); return 0; }
    }
    old = users[i]; users[i].enabled = enabled;
    if (!save_users()) { users[i] = old; printf("Could not save user store.\n"); return 0; }
    printf("User %s %s.\n", name, enabled ? "enabled" : "disabled");
    return 1;
}

static int change_password(const char *name) {
    char a[256] = {0}, b[256] = {0};
    UM_Record old;
    int i, ok = 0;
    if (!require_admin()) return 0;
    i = find_user(name);
    if (i < 0) { printf("User not found.\n"); return 0; }
    if (!read_secret("New password: ", a, sizeof(a)) ||
        !read_secret("Confirm password: ", b, sizeof(b))) goto done;
    if (strcmp(a, b)) { printf("Passwords do not match.\n"); goto done; }
    if (strlen(a) < UM_MIN_PASSWORD) {
        printf("Password must contain at least %d characters.\n", UM_MIN_PASSWORD); goto done;
    }
    old = users[i];
    if (BCryptGenRandom(NULL, users[i].salt, UM_SALT, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0 ||
        !hash_password(a, users[i].salt, UM_ROUNDS, users[i].hash)) {
        users[i] = old; goto done;
    }
    users[i].rounds = UM_ROUNDS;
    if (!save_users()) { users[i] = old; printf("Could not save password change.\n"); goto done; }
    printf("Password changed for %s.\n", name); ok = 1;
done:
    wipe(a, sizeof(a)); wipe(b, sizeof(b));
    return ok;
}

static int drop_user(const char *name) {
    int i = find_user(name);
    uint32_t j, active_admins = 0;
    UM_Record backup[UM_MAX_USERS];
    uint32_t old_count;
    if (!require_admin()) return 0;
    if (same(name, current_user)) { printf("Cannot delete the logged-in account.\n"); return 0; }
    if (i < 0) { printf("User not found.\n"); return 0; }
    if (users[i].role == UM_ADMIN) {
        for (j = 0; j < user_count; ++j)
            if (users[j].role == UM_ADMIN && users[j].enabled) ++active_admins;
        if (users[i].enabled && active_admins <= 1) {
            printf("Cannot delete the last active administrator.\n"); return 0;
        }
    }
    memcpy(backup, users, sizeof(users)); old_count = user_count;
    for (j = (uint32_t)i; j + 1 < user_count; ++j) users[j] = users[j + 1];
    --user_count; memset(&users[user_count], 0, sizeof(users[0]));
    if (!save_users()) {
        memcpy(users, backup, sizeof(users)); user_count = old_count;
        wipe(backup, sizeof(backup)); printf("Could not save user deletion.\n"); return 0;
    }
    wipe(backup, sizeof(backup)); printf("User deleted: %s\n", name); return 1;
}

static void trim_end(char *s) {
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    if (n && s[n - 1] == ';') s[n - 1] = 0;
}

int user_manager_execute_command(const char *command) {
    char copy[256], a[32], b[32], name[UM_NAME];
    int n;
    if (!command || strlen(command) >= sizeof(copy)) return 0;
    strcpy(copy, command); trim_end(copy);
    a[0] = b[0] = name[0] = 0;
    n = sscanf(copy, "%31s %31s %32s", a, b, name);
    if (n < 2) return 0;

    if (same(a, "CREATE") && same(b, "USER")) {
        if (n != 3) printf("Usage: CREATE USER <username>;\n");
        else if (require_admin()) (void)prompt_create(name, UM_USER);
        return 1;
    }
    if (same(a, "SHOW") && same(b, "USERS")) { list_users(); return 1; }
    if (same(a, "DISABLE") && same(b, "USER")) {
        if (n != 3) printf("Usage: DISABLE USER <username>;\n");
        else (void)set_enabled(name, 0);
        return 1;
    }
    if (same(a, "ENABLE") && same(b, "USER")) {
        if (n != 3) printf("Usage: ENABLE USER <username>;\n");
        else (void)set_enabled(name, 1);
        return 1;
    }
    if (same(a, "DROP") && same(b, "USER")) {
        if (n != 3) printf("Usage: DROP USER <username>;\n");
        else (void)drop_user(name);
        return 1;
    }
    if (same(a, "ALTER") && same(b, "USER")) {
        if (n != 3) printf("Usage: ALTER USER <username> PASSWORD;\n");
        else (void)change_password(name);
        return 1;
    }
    if (same(a, "WHOAMI")) {
        printf("Logged in as %s (%s)\n", current_user,
               current_role == UM_ADMIN ? "ADMIN" : "USER");
        return 1;
    }
    return 0;
}
