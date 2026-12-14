
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_PORT 5050
#define BUFFER_SIZE 512

static int send_line(SOCKET server, const char *text)
{
    char buffer[BUFFER_SIZE];
    int length;
    int sent = 0;

    length = snprintf(buffer, sizeof(buffer), "%s\n", text);

    if (length <= 0 || length >= (int)sizeof(buffer))
        return 0;

    while (sent < length)
    {
        int result = send(server, buffer + sent,
                          length - sent, 0);

        if (result <= 0)
            return 0;

        sent += result;
    }

    return 1;
}

static int receive_line(SOCKET server, char *buffer, size_t capacity)
{
    size_t used = 0;

    while (used + 1 < capacity)
    {
        char ch;
        int result = recv(server, &ch, 1, 0);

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
    return 0;
}

static int read_password(char *password, size_t capacity)
{
    size_t used = 0;

    printf("Password: ");

    for (;;)
    {
        int ch = _getch();

        if (ch == '\r' || ch == '\n')
        {
            putchar('\n');
            break;
        }

        if (ch == 3)
        {
            password[0] = '\0';
            return 0;
        }

        if (ch == '\b')
        {
            if (used > 0)
            {
                --used;
                password[used] = '\0';
                printf("\b \b");
            }
            continue;
        }

        if (ch == 0 || ch == 224)
        {
            (void)_getch();
            continue;
        }

        if (ch >= 32 && ch <= 126 && used + 1 < capacity)
        {
            password[used++] = (char)ch;
            putchar('*');
        }
    }

    password[used] = '\0';
    return 1;
}

static void clear_secret(char *value, size_t size)
{
    volatile char *p = value;

    while (size--)
        *p++ = '\0';
}

int main(int argc, char *argv[])
{
    WSADATA wsa;
    SOCKET server;
    struct sockaddr_in address;
    char buffer[BUFFER_SIZE];
    char username[64];
    char password[256];
    char request[BUFFER_SIZE];
    char command[BUFFER_SIZE];
    unsigned short port = DEFAULT_PORT;
    int attempt;
    int authenticated = 0;

    if (argc < 2)
    {
        printf("Usage: Client.exe <server-ip> [port]\n");
        printf("Example: Client.exe 192.168.1.10 5050\n");
        return 1;
    }

    if (argc >= 3)
    {
        long value = strtol(argv[2], NULL, 10);

        if (value < 1 || value > 65535)
        {
            printf("Invalid port number.\n");
            return 1;
        }

        port = (unsigned short)value;
    }

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        printf("Winsock initialization failed.\n");
        return 1;
    }

    server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

    if (server == INVALID_SOCKET)
    {
        printf("Socket creation failed: %d\n", WSAGetLastError());
        WSACleanup();
        return 1;
    }

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(port);

    if (InetPtonA(AF_INET, argv[1], &address.sin_addr) != 1)
    {
        printf("Invalid IPv4 address.\n");
        closesocket(server);
        WSACleanup();
        return 1;
    }

    printf("Connecting to %s:%u...\n", argv[1], (unsigned)port);

    if (connect(server, (struct sockaddr *)&address,
                sizeof(address)) == SOCKET_ERROR)
    {
        printf("Connection failed: %d\n", WSAGetLastError());
        closesocket(server);
        WSACleanup();
        return 1;
    }

    printf("Connected to LuraXDB server.\n\n");

    if (!receive_line(server, buffer, sizeof(buffer)))
        goto connection_lost;

    puts(buffer);

    if (!receive_line(server, buffer, sizeof(buffer)))
        goto connection_lost;

    puts(buffer);

    for (attempt = 1; attempt <= 3; ++attempt)
    {
        printf("\nUsername: ");

        if (!fgets(username, sizeof(username), stdin))
            break;

        username[strcspn(username, "\r\n")] = '\0';

        if (username[0] == '\0' ||
            strchr(username, ' ') != NULL)
        {
            printf("Enter a valid username.\n");
            continue;
        }

        memset(password, 0, sizeof(password));

        if (!read_password(password, sizeof(password)))
            break;

        if (snprintf(request, sizeof(request),
                     "AUTH %s %s", username, password)
            >= (int)sizeof(request))
        {
            printf("Login request is too long.\n");
            clear_secret(password, sizeof(password));
            continue;
        }

        clear_secret(password, sizeof(password));

        if (!send_line(server, request))
            goto connection_lost;

        clear_secret(request, sizeof(request));

        if (!receive_line(server, buffer, sizeof(buffer)))
            goto connection_lost;

        puts(buffer);

        if (strcmp(buffer, "AUTH OK") == 0)
        {
            authenticated = 1;
            break;
        }

        if (strcmp(buffer, "AUTH DENIED") == 0)
            break;
    }

    if (!authenticated)
    {
        printf("Remote login failed.\n");
        goto cleanup;
    }

    if (!receive_line(server, buffer, sizeof(buffer)))
        goto connection_lost;

    puts(buffer);

    printf("\nLuraXDB Remote Client\n");

    for (;;)
    {
        printf("\nLuraXDB-Client> ");

        if (!fgets(command, sizeof(command), stdin))
            break;

        command[strcspn(command, "\r\n")] = '\0';

        if (command[0] == '\0')
            continue;

        if (!send_line(server, command))
            goto connection_lost;

        if (!receive_line(server, buffer, sizeof(buffer)))
            goto connection_lost;

        puts(buffer);

        if (_stricmp(command, "QUIT") == 0)
            break;
    }

    goto cleanup;

connection_lost:
    printf("\nConnection to server was lost.\n");

cleanup:
    clear_secret(password, sizeof(password));
    clear_secret(request, sizeof(request));

    shutdown(server, SD_BOTH);
    closesocket(server);
    WSACleanup();

    return authenticated ? 0 : 1;
}
