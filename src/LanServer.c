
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

static SOCKET g_listener = INVALID_SOCKET;
static SOCKET g_active_client = INVALID_SOCKET;
static HANDLE g_thread = NULL;
static volatile LONG g_running = 0;

static int send_text(SOCKET client, const char *text)
{
    size_t length = strlen(text);
    size_t sent = 0;

    while (sent < length)
    {
        int result = send(client, text + sent,
                          (int)(length - sent), 0);

        if (result <= 0)
            return 0;

        sent += (size_t)result;
    }

    return 1;
}

static int receive_line(SOCKET client, char *buffer, size_t capacity)
{
    size_t used = 0;

    if (capacity < 2)
        return 0;

    while (used + 1 < capacity)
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

        buffer[used++] = ch;
    }

    buffer[used] = '\0';
    return -1;
}

static void secure_clear(char *buffer, size_t size)
{
    volatile char *p = buffer;

    while (size--)
        *p++ = '\0';
}

static int remote_login(SOCKET client)
{
    char line[LAN_LINE_SIZE];
    char username[64];
    char password[256];
    char *separator;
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

            separator = strchr(credentials, ' ');

            if (separator != NULL)
            {
                size_t name_length =
                    (size_t)(separator - credentials);

                if (name_length > 0 &&
                    name_length < sizeof(username) &&
                    strlen(separator + 1) < sizeof(password))
                {
                    memcpy(username, credentials, name_length);
                    username[name_length] = '\0';

                    strcpy(password, separator + 1);
                }
            }
        }

        if (username[0] != '\0' && password[0] != '\0' &&
            user_manager_authenticate_remote(username, password))
        {
            secure_clear(password, sizeof(password));
            secure_clear(line, sizeof(line));

            send_text(client, "AUTH OK\r\n");
            printf("Remote login successful: %s\n", username);
            return 1;
        }

        secure_clear(password, sizeof(password));
        secure_clear(line, sizeof(line));

        if (attempt < LAN_MAX_LOGIN_ATTEMPTS)
        {
            if (!send_text(client, "AUTH FAIL\r\n"))
                return 0;
        }
        else
        {
            send_text(client, "AUTH DENIED\r\n");
            printf("Remote login rejected.\n");
        }
    }

    return 0;
}

static void handle_client(SOCKET client)
{
    char line[LAN_LINE_SIZE];

    send_text(client,
        "LuraXDB Sprint 22 Remote Login\r\n"
        "Send AUTH username password to log in.\r\n");

    if (!remote_login(client))
        return;

    send_text(client,
        "Commands after login: PING, INFO, QUIT\r\n");

    while (InterlockedCompareExchange(&g_running, 1, 1))
    {
        int received = receive_line(client, line, sizeof(line));

        if (received != 1)
            break;

        if (_stricmp(line, "PING") == 0)
        {
            if (!send_text(client, "PONG\r\n"))
                break;
        }
        else if (_stricmp(line, "INFO") == 0)
        {
            if (!send_text(client,
                "LuraXDB authenticated client connection.\r\n"))
                break;
        }
        else if (_stricmp(line, "QUIT") == 0)
        {
            send_text(client, "BYE\r\n");
            break;
        }
        else
        {
            if (!send_text(client,
                "ERR: Sprint 22 supports PING, INFO and QUIT only.\r\n"))
                break;
        }
    }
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
            break;

        g_active_client = accept(g_listener, NULL, NULL);

        if (g_active_client == INVALID_SOCKET)
            continue;

        printf("\nLAN client connected.\n");

        handle_client(g_active_client);

        shutdown(g_active_client, SD_BOTH);
        closesocket(g_active_client);
        g_active_client = INVALID_SOCKET;

        printf("LAN client disconnected.\n");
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

    printf("\nLuraXDB Sprint 22 LAN server listening on port %u.\n",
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

    printf("LuraXDB LAN server stopped.\n");
}
