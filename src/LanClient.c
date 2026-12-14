
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_PORT 5050
#define BUFFER_SIZE 512
#define COMMAND_SIZE 480

static int send_line(SOCKET server, const char *text)
{
    char buffer[BUFFER_SIZE];
    int length;
    int sent = 0;

    length = snprintf(buffer, sizeof(buffer), "%s\n", text);

    if (length < 0 || length >= (int)sizeof(buffer))
        return 0;

    while (sent < length)
    {
        int result = send(server, buffer + sent, length - sent, 0);

        if (result <= 0)
            return 0;

        sent += result;
    }

    return 1;
}

static int receive_line(SOCKET server, char *buffer, size_t capacity)
{
    size_t used = 0;

    if (capacity < 2)
        return 0;

    for (;;)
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

        if (used + 1 >= capacity)
        {
            buffer[0] = '\0';
            return 0;
        }

        buffer[used++] = ch;
    }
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

static void secure_clear(char *value, size_t size)
{
    volatile char *p = value;

    while (size--)
        *p++ = '\0';
}

static int is_simple_command(const char *command)
{
    return _stricmp(command, "PING") == 0 ||
           _stricmp(command, "INFO") == 0 ||
           _stricmp(command, "QUIT") == 0;
}

int main(int argc, char *argv[])
{
    WSADATA wsa;
    SOCKET server = INVALID_SOCKET;
    struct sockaddr_in address;

    char buffer[BUFFER_SIZE];
    char username[64] = "";
    char password[256] = "";
    char request[BUFFER_SIZE];
    char command[COMMAND_SIZE];

    unsigned short port = DEFAULT_PORT;
    int attempt;
    int authenticated = 0;
    int exit_code = 1;

    if (argc < 2)
    {
        printf("Usage: Client.exe <server-ip> [port]\n");
        printf("Example: Client.exe 172.16.200.33 5050\n");
        return 1;
    }

    if (argc >= 3)
    {
        char *end = NULL;
        long value = strtol(argv[2], &end, 10);

        if (end == argv[2] || *end != '\0' ||
            value < 1 || value > 65535)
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
        goto cleanup;
    }

    printf("Connecting to %s:%u...\n", argv[1], (unsigned)port);

    if (connect(server, (struct sockaddr *)&address,
                sizeof(address)) == SOCKET_ERROR)
    {
        printf("Connection failed: %d\n", WSAGetLastError());
        goto cleanup;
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
            goto cleanup;

        username[strcspn(username, "\r\n")] = '\0';

        if (username[0] == '\0' || strchr(username, ' ') != NULL)
        {
            printf("Enter a valid username.\n");
            continue;
        }

        secure_clear(password, sizeof(password));

        if (!read_password(password, sizeof(password)))
            goto cleanup;

        if (snprintf(request, sizeof(request),
                     "AUTH %s %s", username, password)
            >= (int)sizeof(request))
        {
            printf("Login request is too long.\n");
            secure_clear(password, sizeof(password));
            continue;
        }

        secure_clear(password, sizeof(password));

        if (!send_line(server, request))
            goto connection_lost;

        secure_clear(request, sizeof(request));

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
        printf("\nRemote login failed.\n");
        goto cleanup;
    }

    if (!receive_line(server, buffer, sizeof(buffer)))
        goto connection_lost;

    puts(buffer);

    printf("\nLuraXDB Sprint 23 Remote Client\n");
    printf("Enter SQL statements or PING, INFO, QUIT.\n");
    printf("Example: SELECT * FROM employees;\n");

    for (;;)
    {
        printf("\nLuraXDB-Client> ");

        if (!fgets(command, sizeof(command), stdin))
            break;

        if (strchr(command, '\n') == NULL && !feof(stdin))
        {
            int ch;

            while ((ch = getchar()) != '\n' && ch != EOF)
                ;

            printf("Command is too long. Maximum is %d characters.\n",
                   COMMAND_SIZE - 1);
            continue;
        }

        command[strcspn(command, "\r\n")] = '\0';

        if (command[0] == '\0')
            continue;

        if (is_simple_command(command))
        {
            if (!send_line(server, command))
                goto connection_lost;
        }
        else
        {
            if (snprintf(request, sizeof(request),
                         "SQL %s", command) >= (int)sizeof(request))
            {
                printf("SQL request is too long.\n");
                continue;
            }

            if (!send_line(server, request))
                goto connection_lost;

            secure_clear(request, sizeof(request));
        }

        if (!receive_line(server, buffer, sizeof(buffer)))
            goto connection_lost;

        puts(buffer);

        if (_stricmp(command, "QUIT") == 0)
            break;
    }

    exit_code = 0;
    goto cleanup;

connection_lost:
    printf("\nConnection to server was lost.\n");

cleanup:
    secure_clear(password, sizeof(password));
    secure_clear(request, sizeof(request));

    if (server != INVALID_SOCKET)
    {
        shutdown(server, SD_BOTH);
        closesocket(server);
    }

    WSACleanup();

    return exit_code;
}
