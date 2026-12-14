
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#include "LanServer.h"
#include "UserManager.h"

#define LAN_LINE_SIZE 512
#define LAN_MAX_LOGIN_ATTEMPTS 3

/* Implemented in Command.c */
extern void execute_sql_command(const char *sql);

static SOCKET g_listener = INVALID_SOCKET;
static SOCKET g_active_client = INVALID_SOCKET;
static HANDLE g_thread = NULL;
static volatile LONG g_running = 0;

static int send_line(SOCKET client, const char *message)
{
    char buffer[LAN_LINE_SIZE];
    int length;
    int sent = 0;

    length = snprintf(buffer, sizeof(buffer), "%s\r\n", message);

    if (length < 0 || length >= (int)sizeof(buffer))
        return 0;

    while (sent < length)
    {
        int result = send(client, buffer + sent, length - sent, 0);

        if (result <= 0)
            return 0;

        sent += result;
    }

    return 1;
}

/* Returns 1 for a complete line, 0 for disconnect, -1 for oversized input. */
static int receive_line(SOCKET client, char *buffer, size_t capacity)
{
    size_t used = 0;

    if (capacity < 2)
        return -1;

    for (;;)
    {
        char ch;
        int result = recv(client, &ch, 1, 0);

        if (result <= 0)
            return 0;

        if (ch == '\r')
            continue;

        if (ch == '\n')
        {
            buffer[used] = '\0';
            return 1;
        }

        if (used + 1 >= capacity)
        {
            buffer[0] = '\0';
            return -1;
        }

        buffer[used++] = ch;
    }
}

static void secure_clear(char *buffer, size_t size)
{
    volatile char *p = buffer;

    while (size--)
        *p++ = '\0';
}

static int remote_login(SOCKET client, char *logged_user,
                        size_t logged_user_capacity)
{
    char line[LAN_LINE_SIZE];
    char username[64];
    char password[256];
    int attempt;

    for (attempt = 1; attempt <= LAN_MAX_LOGIN_ATTEMPTS; ++attempt)
    {
        int received = receive_line(client, line, sizeof(line));

        if (received != 1)
            return 0;

        username[0] = '\0';
        password[0] = '\0';

        if (strncmp(line, "AUTH ", 5) == 0)
        {
            char *credentials = line + 5;
            char *separator = strchr(credentials, ' ');

            if (separator != NULL)
            {
                size_t name_length = (size_t)(separator - credentials);
                size_t password_length = strlen(separator + 1);

                if (name_length > 0 &&
                    name_length < sizeof(username) &&
                    password_length > 0 &&
                    password_length < sizeof(password))
                {
                    memcpy(username, credentials, name_length);
                    username[name_length] = '\0';
                    memcpy(password, separator + 1, password_length + 1);
                }
            }
        }

        if (username[0] != '\0' &&
            password[0] != '\0' &&
            user_manager_authenticate_remote(username, password))
        {
            snprintf(logged_user, logged_user_capacity, "%s", username);

            secure_clear(password, sizeof(password));
            secure_clear(line, sizeof(line));

            if (!send_line(client, "AUTH OK"))
                return 0;

            printf("\nRemote login successful: %s\n", username);
            return 1;
        }

        secure_clear(password, sizeof(password));
        secure_clear(line, sizeof(line));

        if (attempt < LAN_MAX_LOGIN_ATTEMPTS)
        {
            if (!send_line(client, "AUTH FAIL"))
                return 0;
        }
        else
        {
            (void)send_line(client, "AUTH DENIED");
            printf("\nRemote login rejected.\n");
        }
    }

    return 0;
}

static int is_blocked_user_command(const char *sql)
{
    char first[32] = "";
    char second[32] = "";

    if (sscanf(sql, "%31s %31s", first, second) < 1)
        return 1;

    if (_stricmp(first, "WHOAMI") == 0 ||
        _stricmp(first, "SHOW") == 0 ||
        _stricmp(first, "CREATE") == 0 && _stricmp(second, "USER") == 0 ||
        _stricmp(first, "DROP") == 0 && _stricmp(second, "USER") == 0 ||
        _stricmp(first, "ALTER") == 0 && _stricmp(second, "USER") == 0 ||
        _stricmp(first, "DISABLE") == 0 ||
        _stricmp(first, "ENABLE") == 0)
    {
        return 1;
    }

    return 0;
}

static int is_supported_sql(const char *sql)
{
    char first[32] = "";
    char second[32] = "";

    if (sscanf(sql, "%31s %31s", first, second) < 1)
        return 0;

    if (_stricmp(first, "SELECT") == 0 ||
        _stricmp(first, "UPDATE") == 0 ||
        _stricmp(first, "DELETE") == 0 ||
        _stricmp(first, "INSERT") == 0 ||
        _stricmp(first, "BEGIN") == 0 ||
        _stricmp(first, "COMMIT") == 0 ||
        _stricmp(first, "ROLLBACK") == 0)
    {
        return 1;
    }

    if (_stricmp(first, "CREATE") == 0 &&
        _stricmp(second, "TABLE") == 0)
        return 1;

    if (_stricmp(first, "ALTER") == 0 &&
        _stricmp(second, "TABLE") == 0)
        return 1;

    return 0;
}

static void handle_sql_request(SOCKET client, const char *request)
{
    const char *sql = request + 4;

    while (isspace((unsigned char)*sql))
        ++sql;

    if (*sql == '\0')
    {
        (void)send_line(client, "ERR: SQL statement is empty.");
        return;
    }

    if (is_blocked_user_command(sql))
    {
        (void)send_line(client,
            "ERR: Remote user-management commands are not allowed.");
        return;
    }

    if (!is_supported_sql(sql))
    {
        (void)send_line(client,
            "ERR: SQL command is not supported by the remote interface.");
        return;
    }

    printf("\n[REMOTE SQL] %s\n", sql);

    /*
     * Existing SQL execution writes detailed output to the server console.
     * The client receives an acknowledgement after execution returns.
     */
    execute_sql_command(sql);

    if (!send_line(client,
        "SQL PROCESSED. Check the server console for the SQL result."))
    {
        printf("Could not send SQL acknowledgement to remote client.\n");
    }
}

static void handle_client(SOCKET client)
{
    char line[LAN_LINE_SIZE];
    char logged_user[64] = "";

    (void)send_line(client, "LuraXDB Sprint 23 Remote SQL Server");
    (void)send_line(client, "Authenticate using: AUTH username password");

    if (!remote_login(client, logged_user, sizeof(logged_user)))
        return;

    if (!send_line(client,
        "Commands: PING, INFO, SQL <statement>, QUIT"))
        return;

    while (InterlockedCompareExchange(&g_running, 1, 1))
    {
        int received = receive_line(client, line, sizeof(line));

        if (received == 0)
            break;

        if (received < 0)
        {
            (void)send_line(client, "ERR: Request is too long.");
            break;
        }

        if (_stricmp(line, "PING") == 0)
        {
            if (!send_line(client, "PONG"))
                break;
        }
        else if (_stricmp(line, "INFO") == 0)
        {
            if (!send_line(client,
                "LuraXDB Sprint 23. SQL requests enabled."))
                break;
        }
        else if (_stricmp(line, "QUIT") == 0)
        {
            (void)send_line(client, "BYE");
            break;
        }
        else if (_strnicmp(line, "SQL ", 4) == 0)
        {
            handle_sql_request(client, line);

            if (!InterlockedCompareExchange(&g_running, 1, 1))
                break;
        }
        else
        {
            if (!send_line(client,
                "ERR: Use PING, INFO, SQL <statement> or QUIT."))
                break;
        }
    }

    printf("\nRemote client disconnected: %s\n", logged_user);
}

static DWORD WINAPI lan_server_thread(LPVOID parameter)
{
    (void)parameter;

    while (InterlockedCompareExchange(&g_running, 1, 1))
    {
        fd_set read_set;
        struct timeval timeout;
        int result;

        FD_ZERO(&read_set);
        FD_SET(g_listener, &read_set);

        timeout.tv_sec = 0;
        timeout.tv_usec = 500000;

        result = select(0, &read_set, NULL, NULL, &timeout);

        if (!InterlockedCompareExchange(&g_running, 1, 1))
            break;

        if (result == 0)
            continue;

        if (result == SOCKET_ERROR)
        {
            if (InterlockedCompareExchange(&g_running, 1, 1))
                printf("LAN server select error: %d\n", WSAGetLastError());
            break;
        }

        g_active_client = accept(g_listener, NULL, NULL);

        if (g_active_client == INVALID_SOCKET)
            continue;

        printf("\nLAN client connected.\n");

        /* One client is handled at a time in this Sprint. */
        handle_client(g_active_client);

        shutdown(g_active_client, SD_BOTH);
        closesocket(g_active_client);
        g_active_client = INVALID_SOCKET;
    }

    return 0;
}

int lan_server_start(unsigned short port)
{
    WSADATA wsa;
    struct sockaddr_in address;

    if (g_thread != NULL)
        return 1;

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return 0;

    g_listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

    if (g_listener == INVALID_SOCKET)
    {
        WSACleanup();
        return 0;
    }

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port);

    if (bind(g_listener, (struct sockaddr *)&address,
             sizeof(address)) == SOCKET_ERROR ||
        listen(g_listener, SOMAXCONN) == SOCKET_ERROR)
    {
        closesocket(g_listener);
        g_listener = INVALID_SOCKET;
        WSACleanup();
        return 0;
    }

    InterlockedExchange(&g_running, 1);

    g_thread = CreateThread(
        NULL, 0, lan_server_thread, NULL, 0, NULL);

    if (g_thread == NULL)
    {
        InterlockedExchange(&g_running, 0);
        closesocket(g_listener);
        g_listener = INVALID_SOCKET;
        WSACleanup();
        return 0;
    }

    printf("\nLuraXDB Sprint 23 LAN server listening on port %u.\n",
           (unsigned)port);

    return 1;
}

void lan_server_stop(void)
{
    if (g_thread == NULL)
        return;

    InterlockedExchange(&g_running, 0);

    if (g_active_client != INVALID_SOCKET)
        shutdown(g_active_client, SD_BOTH);

    if (g_listener != INVALID_SOCKET)
        shutdown(g_listener, SD_BOTH);

    WaitForSingleObject(g_thread, INFINITE);

    CloseHandle(g_thread);
    g_thread = NULL;

    if (g_active_client != INVALID_SOCKET)
    {
        closesocket(g_active_client);
        g_active_client = INVALID_SOCKET;
    }

    if (g_listener != INVALID_SOCKET)
    {
        closesocket(g_listener);
        g_listener = INVALID_SOCKET;
    }

    WSACleanup();

    printf("\nLuraXDB LAN server stopped.\n");
}
