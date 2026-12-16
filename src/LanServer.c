#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#include "LanServer.h"
#include "UserManager.h"
#include "Output.h"

#define LAN_LINE_SIZE 512
#define LAN_MAX_LOGIN_ATTEMPTS 3
#define LAN_MAX_RESULT_SIZE (1024u * 1024u)

extern void execute_sql_command(const char *sql);

static SOCKET g_listener = INVALID_SOCKET;
static SOCKET g_active_client = INVALID_SOCKET;
static HANDLE g_thread = NULL;
static volatile LONG g_running = 0;

static int send_all(SOCKET client, const char *data, size_t length)
{
    size_t sent = 0;
    while (sent < length)
    {
        int chunk = (length - sent > 0x7fffffffU)
                    ? 0x7fffffff : (int)(length - sent);
        int result = send(client, data + sent, chunk, 0);
        if (result <= 0)
            return 0;
        sent += (size_t)result;
    }
    return 1;
}

static int send_line(SOCKET client, const char *message)
{
    return send_all(client, message, strlen(message)) &&
           send_all(client, "\r\n", 2);
}

/* 1 = complete line, 0 = disconnected, -1 = oversized line. */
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

static int remote_login(SOCKET client, char *logged_user, size_t capacity)
{
    char line[LAN_LINE_SIZE];
    char username[64];
    char password[256];

    for (int attempt = 1; attempt <= LAN_MAX_LOGIN_ATTEMPTS; ++attempt)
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
            if (separator)
            {
                size_t name_length = (size_t)(separator - credentials);
                size_t password_length = strlen(separator + 1);
                if (name_length > 0 && name_length < sizeof(username) &&
                    password_length > 0 && password_length < sizeof(password))
                {
                    memcpy(username, credentials, name_length);
                    username[name_length] = '\0';
                    memcpy(password, separator + 1, password_length + 1);
                }
            }
        }

        if (username[0] && password[0] &&
            user_manager_authenticate_remote(username, password))
        {
            snprintf(logged_user, capacity, "%s", username);
            secure_clear(password, sizeof(password));
            secure_clear(line, sizeof(line));
            return send_line(client, "AUTH OK");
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
        (_stricmp(first, "CREATE") == 0 && _stricmp(second, "USER") == 0) ||
        (_stricmp(first, "DROP") == 0 && _stricmp(second, "USER") == 0) ||
        (_stricmp(first, "ALTER") == 0 && _stricmp(second, "USER") == 0) ||
        _stricmp(first, "DISABLE") == 0 ||
        _stricmp(first, "ENABLE") == 0)
        return 1;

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
        return 1;

    return (_stricmp(first, "CREATE") == 0 &&
            _stricmp(second, "TABLE") == 0) ||
           (_stricmp(first, "ALTER") == 0 &&
            _stricmp(second, "TABLE") == 0);
}

/* Wire format: RESULT <byte-count> CRLF, followed by exactly byte-count bytes. */
static int send_result(SOCKET client, const char *data, size_t length)
{
    char header[64];
    int header_length;

    if (length > LAN_MAX_RESULT_SIZE)
        return send_line(client, "ERR: SQL output exceeded the 1 MB response limit.");

    header_length = snprintf(header, sizeof(header), "RESULT %lu\r\n",
                             (unsigned long)length);
    if (header_length < 0 || (size_t)header_length >= sizeof(header))
        return 0;

    if (!send_all(client, header, (size_t)header_length))
        return 0;

    return length == 0 || send_all(client, data, length);
}

static void handle_sql_request(SOCKET client, const char *request)
{
    const char *sql = request + 4;
    const char *result;
    size_t result_length = 0;

    while (isspace((unsigned char)*sql))
        ++sql;

    if (*sql == '\0')
    {
        (void)send_line(client, "ERR: SQL statement is empty.");
        return;
    }
    if (is_blocked_user_command(sql))
    {
        (void)send_line(client, "ERR: Remote user-management commands are not allowed.");
        return;
    }
    if (!is_supported_sql(sql))
    {
        (void)send_line(client, "ERR: SQL command is not supported by the remote interface.");
        return;
    }

    output_capture_begin();
    execute_sql_command(sql);
    result = output_capture_end(&result_length);

    if (!send_result(client, result, result_length))
        printf("Could not send SQL result to remote client.\n");

    output_capture_discard();
}

static void handle_client(SOCKET client)
{
    char line[LAN_LINE_SIZE];
    char logged_user[64] = "";

    (void)send_line(client, "LuraXDB Sprint 24 Remote SQL Server");
    (void)send_line(client, "Authenticate using: AUTH username password");

    if (!remote_login(client, logged_user, sizeof(logged_user)))
        return;

    if (!send_line(client, "Commands: PING, INFO, SQL <statement>, QUIT"))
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
            if (!send_line(client, "LuraXDB Sprint 24. Client-only SQL output enabled."))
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
        }
        else
        {
            if (!send_line(client, "ERR: Use PING, INFO, SQL <statement> or QUIT."))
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
        /* Single-client/serialized execution remains intentional in this sprint. */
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

    if (bind(g_listener, (struct sockaddr *)&address, sizeof(address)) == SOCKET_ERROR ||
        listen(g_listener, SOMAXCONN) == SOCKET_ERROR)
    {
        closesocket(g_listener);
        g_listener = INVALID_SOCKET;
        WSACleanup();
        return 0;
    }

    InterlockedExchange(&g_running, 1);
    g_thread = CreateThread(NULL, 0, lan_server_thread, NULL, 0, NULL);
    if (!g_thread)
    {
        InterlockedExchange(&g_running, 0);
        closesocket(g_listener);
        g_listener = INVALID_SOCKET;
        WSACleanup();
        return 0;
    }

    printf("\nLuraXDB Sprint 24 LAN server listening on port %u.\n", (unsigned)port);
    return 1;
}

void lan_server_stop(void)
{
    if (!g_thread)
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
